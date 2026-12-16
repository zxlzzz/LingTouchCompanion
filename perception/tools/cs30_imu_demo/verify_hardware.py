import json
from pathlib import Path
import time
import urllib.request
import numpy as np


def request(path,body=None):
    data=None if body is None else json.dumps(body).encode()
    req=urllib.request.Request('http://127.0.0.1:8787'+path,data=data,
        headers={'Content-Type':'application/json'})
    with urllib.request.urlopen(req,timeout=10) as response:
        return json.load(response)


states=[]
for _ in range(12):
    states.append(request('/state'))
    time.sleep(.5)
previous=request('/state')
request('/configure',{'running':False})
try:
    state=request('/state')
    if not state['ready']:
        raise RuntimeError(state.get('error','no complete frame'))
    results=[]
    for k in (1,3,16):
        result=request('/configure',{'k':k})
        exported=request('/matrix.json')
        counts=np.asarray(result['obstacle_subblocks'])
        assert np.asarray(exported).shape==(6,9)
        assert np.array_equal(np.asarray(exported),counts>=k)
        results.append({'k':k,'lit':int(np.sum(exported))})
    assert results[0]['lit']>=results[1]['lit']>=results[2]['lit']
    request('/configure',{'k':3})
    snapshot=Path(request('/save',{})['directory'])
    raw=np.fromfile(snapshot/'depth.raw',dtype='<u2')
    common,counts=np.unique(raw,return_counts=True)
    order=np.argsort(counts)[-12:][::-1]
    summary={'sampled_states':len(states),'completed_frame_span':states[-1].get('frames',0)-states[0].get('frames',0),
        'ready_states':sum(s.get('ready',False) for s in states),
        'valid_depth_fraction_range':[min(s.get('valid_depth_fraction',0) for s in states),max(s.get('valid_depth_fraction',0) for s in states)],
        'lit_dots_range':[min((s.get('lit_dots') or 0) for s in states),max((s.get('lit_dots') or 0) for s in states)],
        'processing_ms_median':float(np.median([s.get('process_ms',0) for s in states])),
        'pitch_down_deg_last':state['pitch_down_deg'],'roll_right_down_deg_last':state['roll_right_down_deg'],
        'raw_depth_min_max':[int(raw.min()),int(raw.max())],
        'raw_depth_nonzero_fraction':float((raw>0).mean()),
        'raw_depth_top_values':[{'value':int(common[i]),'count':int(counts[i])} for i in order],
        'raw_depth_nonzero_percentiles':np.percentile(raw[raw>0],[0,10,50,90,100]).tolist() if np.any(raw>0) else [],
        'byteswapped_valid_fraction_100_6000':float(((raw.byteswap()>=100)&(raw.byteswap()<=6000)).mean()),
        'k_export_checks':results,'snapshot':str(snapshot)}
    output={'summary':summary,'states':states}
    (snapshot/'hardware-validation.json').write_text(json.dumps(output,ensure_ascii=False,indent=2),encoding='utf-8')
    print(json.dumps(summary,ensure_ascii=False,indent=2))
finally:
    request('/configure',{'k':previous['k'],'running':previous['running']})
