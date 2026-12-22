"""Check committed evidence with Python 3 only. No weights or photos required."""
from pathlib import Path
import json
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def check_summary(folder, script):
    path = ROOT / folder
    output = subprocess.check_output([sys.executable, script], cwd=path, text=True)
    if output.splitlines() != (path / 'summary.txt').read_text().splitlines():
        raise ValueError(f'{folder} summary differs from replay log')


def check_world(log, expected):
    rows = [line.split() for line in (ROOT / log).read_text().splitlines()
            if line.startswith('RESULT ')]
    if [int(row[1]) for row in rows] != list(range(5)):
        raise ValueError(f'{log} missing or reordered samples')
    for row in rows:
        scores = list(map(float, row[2:row.index('maxdiff')]))
        if len(scores) != expected or any(not 0 <= s <= 100 for s in scores):
            raise ValueError(f'{log} invalid scores')
        if any((s >= 30) != (scores[0] >= 30) for s in scores):
            raise ValueError(f'{log} conversion changed decision for sample {row[1]}')


if __name__ == '__main__':
    check_summary('grounding-dino-tiny', 'report.py')
    check_summary('yoloe-v8s-seg/offline5', 'ys.py')
    check_world('yolo-world-v2.1-s/R3/offline5/results.log', 4)
    check_world('yolo-world-v2.1-m/check.log', 5)
    labels = json.loads((ROOT / 'yolo-world-v2.1-m/world14m.json').read_text())
    other = json.loads((ROOT / 'yoloe-v8s-seg/offline5/world14.json').read_text())
    if len(set(labels)) != 14 or labels != other:
        raise ValueError('R3 vocabulary mismatch')
    print('OK: two summaries, ten World replay rows and R3 label order')
