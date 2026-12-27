# Paired cost per config vs "off" from perf_harness jsonl rows (median of per-repeat differences).
import json, sys, statistics as st
def load(p):
    rows=[json.loads(l) for l in open(p)]
    return [r for r in rows if 'config' in r]
def gpu_ms(r):
    g=r['gpu_timing']['gpu_frame_ms']
    return g['median_ms'] if isinstance(g,dict) else g
def table(p):
    rows=load(p); out={}
    poses=sorted({r['pose'] for r in rows}); cfgs=[]
    for r in rows:
        if r['config'] not in cfgs: cfgs.append(r['config'])
    for pose in poses:
        by={}
        for r in rows:
            if r['pose']==pose: by.setdefault(r['config'],{})[r['rep']]=(gpu_ms(r), r.get('cpu_frame_ms'))
        off=by.get('off',{})
        out[pose]={'off_ms': st.median(v[0] for v in off.values()) if off else None}
        for c in cfgs:
            if c=='off' or c not in by: continue
            d=[by[c][k][0]-off[k][0] for k in by[c] if k in off]
            out[pose][c]=(st.median(d), min(d), max(d), len(d)) if d else None
    return poses,cfgs,out
if __name__=='__main__':
    for p in sys.argv[1:]:
        poses,cfgs,out=table(p)
        print('##',p)
        print('config'.ljust(28)+''.join(q.rjust(26) for q in poses))
        print('off (GPU frame ms)'.ljust(28)+''.join(('%.2f'%out[q]['off_ms']).rjust(26) for q in poses))
        for c in cfgs:
            if c=='off': continue
            line=c.ljust(28)
            for q in poses:
                v=out[q].get(c)
                line+=(('%+.2f [%+.2f..%+.2f] n=%d'%v) if v else '-').rjust(26)
            print(line)
