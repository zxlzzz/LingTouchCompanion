import argparse
import json
from pathlib import Path
import numpy as np

parser=argparse.ArgumentParser()
parser.add_argument('run',type=Path)
args=parser.parse_args()
records=[]
for line in (args.run/'frames.jsonl').read_text(encoding='utf-8').splitlines():
    try:
        records.append(json.loads(line))
    except json.JSONDecodeError:
        pass  # Writer may currently be appending the last line.
if not records:
    parser.error('没有可用的完整帧')
def latest_file(name):
    files = sorted(args.run.glob('snapshot-*/' + name))
    return files[-1].relative_to(args.run).as_posix() if files else None

last=records[-120:]
processing=[r['process_ms'] for r in last]
intervals=np.diff([r['capture_time_ns'] for r in last])/1e9
summary={'completed_frames_at_check':len(records),'recent_window_frames':len(last),
    'recent_processing_ms_p50_p95_max':np.percentile(processing,[50,95,100]).tolist(),
    'recent_frame_interval_s_p50_p95':np.percentile(intervals,[50,95]).tolist() if len(intervals) else [],
    'algorithm':'native_imu_depth_no_yolo_no_ground_fit',
    'camera_height_m':last[-1]['camera_height_m'],'raw_reference':'reference.json',
    'k_export_checks':latest_file('hardware-validation.json'),
    'visual_comparison':latest_file('comparison.png'),
    'validation_limit':'Single real scene, no annotated detection accuracy or multi-pose invariance measurement yet.'}
(args.run/'validation-summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2),encoding='utf-8')
print(json.dumps(summary,ensure_ascii=False,indent=2))
