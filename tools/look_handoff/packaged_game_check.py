import json,sys,time,urllib.request,shutil,os
import numpy as np
from PIL import Image
A,E,DIST=sys.argv[1],sys.argv[2],sys.argv[3]
os.makedirs(E,exist_ok=True)
def call(m,p,b=None):
    req=urllib.request.Request(A+p,data=json.dumps(b).encode() if b is not None else None,method=m,headers={'Content-Type':'application/json'})
    try: return json.load(urllib.request.urlopen(req,timeout=30))
    except Exception as e: return {'ERR':str(e)}
for path in ('/api/ui/click','/api/ui_click'):
    r=call('POST',path,{'x':640,'y':464}); print(path,str(r)[:120])
    if r.get('consumed'): break
time.sleep(3); print('new game',str(call('POST','/api/ui/click',{'x':640,'y':354}))[:120]); time.sleep(15)
q=call('GET','/api/quality'); wx=call('GET','/api/weather').get('weather',{})
on=sorted(k for k,v in q.get('knobs',{}).items() if v['type']=='bool' and v['value'])
print('tier',q.get('tier'),'overrides',q.get('overrides'),'on:',on)
print('weather at start (from game.json):',{k:wx.get(k) for k in('owned','preset','rain','wetness','puddles','overcast','fog')})
call('POST','/api/daynight/set',{'enabled':True,'paused':True,'timeOfDay':14}); time.sleep(10)
OLD=json.load(open('tools/look_handoff/inputs/old_look_overrides.json'))
def shot(tag):
    time.sleep(8); p=call('GET','/api/screenshot').get('path'); p=p if os.path.isabs(p) else os.path.join(DIST,p)
    shutil.copy(p,f'{E}/game_{tag}.png'); return np.asarray(Image.open(p).convert('RGB')).astype(int)
f={}
f['rain_default']=shot('rain_default')
call('POST','/api/weather',{'reset':True}); f['clear_default']=shot('clear_default'); f['clear_default2']=shot('clear_default2')
call('POST','/api/quality',{'tier':'60','clear_overrides':True,'overrides':OLD}); f['clear_old']=shot('clear_old')
call('POST','/api/quality',{'tier':'60','clear_overrides':True})
call('POST','/api/weather',{'preset':'storm','transitionSeconds':0,'wetness':1,'puddles':0.6}); f['storm_default']=shot('storm_default')
call('POST','/api/weather',{'reset':True})
d=lambda a,b: round(float((np.abs(f[a]-f[b]).max(2)>2).mean())*100,2)
out={'host':'packaged game LookLabGame.exe --test (GameApiService)','tier':q.get('tier'),'bools_on':on,'weather_at_start':wx,
     'pct_changed_gt2':{'default_vs_old':d('clear_default','clear_old'),'default_vs_default_again':d('clear_default','clear_default2'),'rain_vs_clear':d('rain_default','clear_default'),'storm_vs_clear':d('storm_default','clear_default')}}
print(out['pct_changed_gt2']); json.dump(out,open(E+'/game_check.json','w'),indent=1,default=str)
