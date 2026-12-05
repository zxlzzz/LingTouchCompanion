"""Check the published fixture using Python's standard library only.

Optional --pr15-probe runs the real CameraRotationEstimator/RotationSession.
This checks measurements and numerical conventions, not obstacle accuracy.
"""
import argparse
from array import array
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess
import sys


def check(condition, message):
    if not condition:
        raise ValueError(message)


def read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def read_lines(path):
    return [json.loads(line) for line in path.read_text(encoding='utf-8').splitlines() if line.strip()]


def normalize(vector):
    length = math.sqrt(sum(x*x for x in vector))
    check(length > 1e-12, 'Cannot normalize zero vector')
    return [x/length for x in vector]


def multiply(a, b):
    w,x,y,z = a
    W,X,Y,Z = b
    return [w*W-x*X-y*Y-z*Z, w*X+x*W+y*Z-z*Y,
            w*Y-x*Z+y*W+z*X, w*Z+x*Y-y*X+z*W]


def inverse(q):
    return [q[0],-q[1],-q[2],-q[3]]


def axis_quat(axis, degrees):
    result = [math.cos(math.radians(degrees)/2),0.,0.,0.]
    result[axis+1] = math.sin(math.radians(degrees)/2)
    return result


def attitude(euler):
    roll,pitch,yaw = euler
    return multiply(multiply(axis_quat(2,yaw),axis_quat(1,pitch)),axis_quat(0,roll))


def mean_quat(samples):
    quaternions = [attitude(s['euler_deg']) for s in samples]
    covariance = [[sum(q[i]*q[j] for q in quaternions) for j in range(4)] for i in range(4)]
    result = quaternions[0]
    for _ in range(64):
        result = normalize([sum(row[j]*result[j] for j in range(4)) for row in covariance])
    return result


def matrix(q):
    w,x,y,z = normalize(q)
    return [[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],
            [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],
            [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]]


def transpose(a):
    return [list(row) for row in zip(*a)]


def product(a, b):
    return [[sum(a[i][k]*b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def difference(a, b):
    return max(abs(a[i][j]-b[i][j]) for i in range(3) for j in range(3))


def cross(a, b):
    return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]]


def relative(mount, first, current):
    return product(product(mount,matrix(multiply(inverse(first),current))),transpose(mount))


def angles(rotation):
    return {'yaw_right_deg':math.degrees(math.atan2(rotation[0][2],rotation[2][2])),
            'pitch_down_deg':math.degrees(math.asin(max(-1.,min(1.,rotation[1][2])))),
            'roll_clockwise_deg':math.degrees(math.atan2(rotation[1][0],rotation[1][1]))}


def level(rotation):
    forward = normalize([rotation[0][2],0.,rotation[2][2]])
    down = [0.,1.,0.]
    right = cross(down,forward)
    return product([right,down,forward],rotation)


def matrix_quat(m):
    trace = sum(m[i][i] for i in range(3))
    if trace > 0:
        s = math.sqrt(trace+1)*2
        return normalize([s/4,(m[2][1]-m[1][2])/s,(m[0][2]-m[2][0])/s,(m[1][0]-m[0][1])/s])
    i = max(range(3),key=lambda n:m[n][n])
    j,k = (i+1)%3,(i+2)%3
    s = math.sqrt(1+m[i][i]-m[j][j]-m[k][k])*2
    q = [(m[k][j]-m[j][k])/s,0.,0.,0.]
    q[i+1] = s/4
    q[j+1] = (m[i][j]+m[j][i])/s
    q[k+1] = (m[i][k]+m[k][i])/s
    return normalize(q)


def probe_call(executable, values):
    result = subprocess.run([str(executable)],input=' '.join(str(v) for v in values),
        capture_output=True,text=True,encoding='utf-8',check=True,timeout=10)
    return json.loads(result.stdout)


def verify(data, probe=None):
    manifest = read(data/'manifest.json')
    for name,expected in manifest['files'].items():
        check(hashlib.sha256((data/name).read_bytes()).hexdigest()==expected,'SHA-256 mismatch: '+name)
    print('PASS fixture SHA-256 checks')
    horizontal = read_lines(data/'calibration/horizontal.jsonl')
    down = read_lines(data/'calibration/down.jsonl')
    reference = read(data/'calibration/reference.json')
    expected = read(data/'compatibility.json')
    check(len(horizontal)==29 and len(down)==30,'Unexpected IMU sample count')
    for samples in (horizontal,down):
        check(all(s['time_ns']>0 for s in samples),'Invalid monotonic time')
        check(all(a['time_ns']<=b['time_ns'] for a,b in zip(samples,samples[1:])),'Unordered samples')
    first,current = mean_quat(horizontal),mean_quat(down)
    stored_down = attitude(reference['mean_down_euler_deg'])
    check(min(max(abs(a-b) for a,b in zip(current,stored_down)),max(abs(a+b) for a,b in zip(current,stored_down)))<1e-10,
          'Averaged downward orientation differs from the raw samples')
    x,y,z,w = reference['reference_world_from_imu_xyzw']
    stored = [w,x,y,z]
    check(min(max(abs(a-b) for a,b in zip(first,stored)),max(abs(a+b) for a,b in zip(first,stored)))<1e-10,
          'Averaged reference quaternion differs from stored value')
    mount = reference['camera_from_imu']
    identity = [[1.,0,0],[0,1.,0],[0,0,1.]]
    check(difference(product(mount,transpose(mount)),identity)<1e-10,'Nonorthogonal mounting')
    check(abs(sum(mount[0][i]*cross(mount[1],mount[2])[i] for i in range(3))-1)<1e-10,'Mirrored mounting')
    rotation = relative(mount,first,current)
    actual_angles = angles(rotation)
    for key,value in expected['same_zero_and_mount_pr15_angles_deg'].items():
        check(abs(actual_angles[key]-value)<1e-8,'Relative angle mismatch: '+key)
    wrong_angles = angles(relative(expected['pr15_default_mount'],first,current))
    check(actual_angles['pitch_down_deg']>0 and wrong_angles['pitch_down_deg']<0,'Mounting counterexample lost')
    print('PASS 29 horizontal / 30 downward samples, quaternion average, mounting and rotation conventions')

    frame = read(data/'scene/frame.json')
    bits = read(data/'scene/matrix.json')
    k = frame['k']
    for row in range(6):
        for col in range(9):
            count = sum(frame['fine_obstacles'][row*4+y][col*4+x] for y in range(4) for x in range(4))
            check(count==frame['obstacle_subblocks'][row][col],'Fine/coarse count mismatch')
            check(bits[row][col]==int(count>=k)==frame['matrix'][row][col],'K export mismatch')
    check(sum(map(sum,bits))==17,'Expected saved frame to light 17 cells')
    values = array('H')
    values.frombytes((data/'scene/depth.raw').read_bytes())
    if sys.byteorder!='little':values.byteswap()
    check(len(values)==640*480,'Depth dimensions mismatch')
    valid = sum(100<=v<=5000 for v in values)
    # Native valid_pixels additionally requires an invertible undistortion ray.
    # A range-only count is therefore an upper bound, not an equal quantity.
    check(0<=frame['valid_pixels']<=valid,'Native validity count exceeds raw range count')
    display_valid = sum(100<=v<=6000 for v in values)
    check(abs(display_valid/len(values)-frame['valid_depth_fraction'])<1e-12,'Display depth validity mismatch')
    frame_rotation = relative(mount,first,attitude(frame['raw_imu_euler_deg']))
    check(difference(level(frame_rotation),frame['level_from_camera'])<1e-10,'Frame tilt correction mismatch')
    sequence = read_lines(data/'scene/sequence.jsonl')
    check(len(sequence)==12,'Expected 12 sampled states')
    for state in sequence:
        check(state['ready'],'Incomplete sampled state')
        for row in range(6):
            for col in range(9):
                check(state['matrix'][row][col]==int(state['obstacle_subblocks'][row][col]>=state['k']),'Sequence K mismatch')
    print('PASS 640x480 native depth, saved-frame tilt, 10 cm -> 40 cm -> K -> 9x6, and 12-state sequence')
    output = {'fixture':manifest['dataset'],'fixture_files_checked':len(manifest['files']),
        'horizontal_samples':len(horizontal),'down_samples':len(down),
        'same_zero_and_mount_pitch_deg':actual_angles['pitch_down_deg'],
        'same_pose_other_rig_mount_pitch_deg':wrong_angles['pitch_down_deg'],
        'saved_frame_lit_cells':17,'sequence_states':len(sequence),
        'raw_range_100_5000_pixels':valid,'recorded_native_valid_pixels':frame['valid_pixels'],
        'polled_processing_ms_median':statistics.median(s['process_ms'] for s in sequence),
        'native_probe_run':probe is not None,
        'scope':'Data integrity and numerical compatibility; no annotated obstacle accuracy or absolute angle ground truth.'}
    if probe:
        revision = subprocess.run([str(probe),'--revision'],capture_output=True,text=True,check=True,timeout=10).stdout.strip()
        result = probe_call(probe,[0,*sum(mount,[]),*first,*current])
        error = difference([result['rotation'][i:i+3] for i in range(0,9,3)],rotation)
        check(result['status']=='ok' and error<1e-10,'PR15 real-pose matrix disagreement')
        qmount = matrix_quat(mount)
        errors=[]
        for yaw in (-170.,-90.,-25.,0.,45.,170.):
            for pitch in (-35.,40.):
                for roll in (-17.,23.):
                    qcamera = multiply(multiply(axis_quat(1,yaw),axis_quat(0,-pitch)),axis_quat(2,roll))
                    qcurrent = multiply(first,multiply(multiply(inverse(qmount),qcamera),qmount))
                    result = probe_call(probe,[0,*sum(mount,[]),*first,*qcurrent])
                    actual = [result['rotation'][i:i+3] for i in range(0,9,3)]
                    errors.append(difference(actual,matrix(qcamera)))
        check(max(errors)<1e-10,'Composite rotation disagreement')
        sessions=[]
        # This uses the real samples, but deliberately substitutes the averaged
        # downward attitude 100 ms after the final horizontal sample. It checks
        # session calibration arithmetic, not actual hardware time matching.
        for name,m in [('actual_measured_mount',mount),('pr15_global_default_mount',expected['pr15_default_mount'])]:
            inputs=[1,*sum(m,[]),len(horizontal)]
            for s in horizontal:
                inputs.extend([s['time_ns'],*s['euler_deg'],*s['accel_g'],*s['gyro_dps']])
            # The captured mean downward Euler angles are an explicit input.
            inputs.extend(reference['mean_down_euler_deg'])
            sessions.append({'configuration':name,**probe_call(probe,inputs)})
        check(all(s['reference_ok'] for s in sessions),'Session reference failed')
        check(sessions[0]['estimate']['angles']['pitch_down_deg']>0 and sessions[1]['estimate']['angles']['pitch_down_deg']<0,
            'Session mounting direction mismatch')
        output.update({'native_probe_revision':revision,'native_real_pose_matrix_max_difference':error,
            'native_composite_pose_cases':len(errors),'native_composite_max_matrix_difference':max(errors),
            'session_replay_time_model':'Downward mean is explicitly retimed to horizontal_end + 100 ms; calibration arithmetic only, not hardware synchronization.',
            'session_calibration_arithmetic_replay':sessions})
        print('PASS PR15 native estimator: captured mean poses and 24 composite rotations; session calibration arithmetic')
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--data',type=Path,default=Path(__file__).resolve().parent/'fixtures/2026-12-05-pc-rig')
    parser.add_argument('--pr15-probe',type=Path)
    parser.add_argument('--report',type=Path)
    args = parser.parse_args()
    report = verify(args.data,args.pr15_probe)
    if args.report:
        args.report.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8',newline='\n')
    print(json.dumps(report,ensure_ascii=False,indent=2))


if __name__=='__main__':
    main()
