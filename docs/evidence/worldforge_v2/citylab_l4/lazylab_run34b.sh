#!/usr/bin/env bash
# L4 run 34 (pm_chain778.txt): the far-chunk tier's cost at the 300 u pose, on and off, one engine; and the atomic refinement.
set -u
PORT=8612; API="http://localhost:$PORT"; ROOT="C:/Users/bpete/Documents/GitHub/phyxel"
PROJ="C:/Users/bpete/AppData/Local/Temp/claude/74b20db4d358e746/f3c1eb44-5225-42be-9ba1-295ea5d465cb/scratchpad/LazyLab"
EV="$ROOT/docs/evidence/worldforge_v2/citylab_l4"; LOG="$TEMP/lazylab_run34b_engine.log"; EXE="$ROOT/build/editor/Release/phyxel.exe"
tasklist //FI "IMAGENAME eq phyxel.exe" | grep -q phyxel.exe && { echo "an engine is already running"; exit 1; }
stop_engine() { powershell.exe -NoProfile -Command "Get-CimInstance Win32_Process -Filter \"Name='phyxel.exe'\" | Where-Object { \$_.CommandLine -match 'LazyLab' } | ForEach-Object { Stop-Process -Id \$_.ProcessId -Force }" >/dev/null 2>&1; }
shot() { local P; P=$(curl -s -m 30 "$API/api/screenshot" | python -I -c "import json,sys;print(json.load(sys.stdin).get('path',''))" | tr -d '\r'); [ -n "$P" ] && cp "$ROOT/$P" "$EV/lazylab_run34b_$1.png" && echo "shot $1"; }
far() { curl -s -m 30 -X POST "$API/api/debug/far_lod" -H 'Content-Type: application/json' -d "$1" | python -I -c "import json,sys
try:
    d=json.load(sys.stdin); print('far_lod',d.get('far_lod'),'chunks',d.get('far_chunks'),'instances',d.get('far_instances'))
except Exception: print('unreadable')" | tr -d '\r'; }
sample() { python -I - "$1" <<'PY'
import json,sys,time,urllib.request
rows=[]
for i in range(12):
    try:
        d=json.load(urllib.request.urlopen('http://localhost:8612/api/debug/engine_timing',timeout=20)); rows.append((d.get('fps'),d.get('gpu_frame_ms'),d.get("draw_calls", d.get("drawCalls"))))
    except Exception as e: rows.append((None,None,None))
    time.sleep(2)
print(sys.argv[1],'RAW (fps, gpu_frame_ms, far_triangles):',[(round(a,1) if a else a, round(b,2) if b else b, c) for a,b,c in rows])
f=sorted(a for a,_,_ in rows if a); g=sorted(b for _,b,_ in rows if b)
print(sys.argv[1],'median fps',f[len(f)//2] if f else None,'median gpu_frame_ms',g[len(g)//2] if g else None,'distinct fps values',len(set(round(a,1) for a in f)))
PY
}
: > "$LOG"; echo "START $(date '+%F %T') exe $(ls -l --time-style=+%F_%T "$EXE" | awk '{print $6}')"
"$EXE" --project "$PROJ" --port "$PORT" >> "$LOG" 2>&1 &
for i in $(seq 1 100); do curl -s -m 3 "$API/api/status" >/dev/null 2>&1 && break; sleep 3; done
sleep 30
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-2950,"y":536,"z":-1040},"yaw":0,"pitch":-16}' >/dev/null
sleep 30; echo "1750 u: $(far '{}')"
curl -s -m 10 -X POST "$API/api/camera" -H 'Content-Type: application/json' -d '{"mode":"free","position":{"x":-1500,"y":186,"z":-1040},"yaw":0,"pitch":-26}' >/dev/null
for t in 1 2 3 4 5 6; do sleep 1; echo "  +${t}s after arriving at 300 u: $(far '{}')"; done
sleep 50; echo "300 u settled: $(far '{}')"; shot a_300u_tier_on
sample "TIER ON "
echo "tier off: $(far '{"enabled":false}')"; sleep 15
sample "TIER OFF"
echo "tier on again: $(far '{"enabled":true}')"; sleep 30; echo "  $(far '{}')"
sample "TIER ON2"
echo "memory $(tasklist //FI "IMAGENAME eq phyxel.exe" | grep phyxel.exe | awk '{print $5}') K"; stop_engine; echo "END $(date '+%T')"
