"""Subprocess crash recovery and the shipped replay command, standard library only."""
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

writer, replay, scratch = sys.argv[1:]
Path(scratch).mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="crash-", dir=scratch) as temporary:
    root=Path(temporary)
    original=root/"original"
    subprocess.run([writer,str(original)],check=True,timeout=20)
    recovered=subprocess.run([replay,"replay",str(original)],capture_output=True,text=True,encoding="utf-8",errors="replace",timeout=20)
    assert recovered.returncode==0,recovered.stderr
    summary=re.search(r"REPLAY_COMPLETE frames=(\d+) imu_notifies=(\d+) imu_samples=(\d+)",recovered.stdout)
    assert summary and all(int(number)>=3 for number in summary.groups()),recovered.stdout
    timestamps=[int(number) for number in re.findall(r"^(?:FRAME|IMU_NOTIFY) time_ns=(-?\d+)",recovered.stdout,re.MULTILINE)]
    assert timestamps==sorted(timestamps)
    print("PASS abrupt exit recovers committed frames and raw IMU; replay order is monotonic")
    truncated=root/"truncated"
    shutil.copytree(original,truncated)
    path=truncated/"recording.ltrec"
    with path.open("r+b") as stream:
        stream.truncate(path.stat().st_size-1)
    result=subprocess.run([replay,"replay",str(truncated)],capture_output=True,text=True,encoding="utf-8",errors="replace",timeout=20)
    assert result.returncode==0 and "REPLAY_COMPLETE" in result.stdout,result.stderr
    print("PASS incomplete last record is discarded and the earlier prefix replays")
    corrupted=root/"corrupted"
    shutil.copytree(original,corrupted)
    path=corrupted/"recording.ltrec"
    with path.open("r+b") as stream:
        header=stream.read(16)
        metadata_size=struct.unpack_from("<I",header,8)[0]
        payload=16+metadata_size+32
        stream.seek(payload)
        old=stream.read(1)
        stream.seek(payload)
        stream.write(bytes([old[0]^0x80]))
    result=subprocess.run([replay,"replay",str(corrupted)],capture_output=True,text=True,encoding="utf-8",errors="replace",timeout=20)
    assert result.returncode!=0 and "CRC" in result.stderr and "byte" in result.stderr,result.stderr
    print("PASS complete record corruption reports its byte offset and fails replay")
    print(summary.group(0))
