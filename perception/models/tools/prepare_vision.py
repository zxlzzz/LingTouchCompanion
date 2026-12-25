"""Download and verify model assets for the selected mobile platform."""
import argparse
import hashlib
from pathlib import Path
import tempfile
from urllib.request import urlretrieve


ROOT = Path(__file__).resolve().parents[3]
BASE = "https://github.com/cxy0322/LingTouchCompanion/releases/download/edge-vision-v1"
ANDROID = "apps/android/app/src/main/assets"
HARMONY = "apps/harmony/entry/src/main/resources/rawfile/models"
ASSETS = {
    "android": {
        f"{ANDROID}/models/coco.onnx": "92b3c09370e6b7c499307fcd68ce13f01aac088a4f6b1f9fc75e46e6cfda70de",
        f"{ANDROID}/models/world14.onnx": "d3f278fb9367fbc84bacfe79d43c84e6a12eb9cf99f27c518a089608f1a83c7b",
        f"{ANDROID}/models/world14m.onnx": "9af9979cb01152fee418bf99882eedbbb629644d73482513c2fb3418929551f5",
        f"{ANDROID}/ocr/ocr_det.onnx": "193bab7a04fca699a6c82e6abb5b81bdb28177f0abd4062552b04908dafb19f8",
        f"{ANDROID}/ocr/ocr_rec.onnx": "9ef676d6ed3c88256a2d92c640c44f25b0c40947e111b14b8be8f594091563e6",
        f"{ANDROID}/ocr/ocr_rec.yml": "66170210bad538e83fff3c4a3867e547d6bf20b50d64b20347c4b913f3034ea1",
    },
    "harmony": {
        f"{HARMONY}/coco.ms": "df17c0bdedfcac156f241f7e61e02577f66700fb64ea78be8de4f8e096e08d00",
        f"{HARMONY}/det.ms": "2276dc827aff9ec5c1c52b800dc94e5cd5efa43f18ada409867a90b1fe9a7131",
        f"{HARMONY}/fixed.ms": "8aef64694d5a5c4f6275dec6fc010904ae9dadfb13e00acf5eccf134f921fcdb",
        f"{HARMONY}/world14.ms": "097ce7f4b93ea198a5f832df9b2e4331e22815aacc3a0e92b8f182376aa6eb3b",
        f"{HARMONY}/world14m.ms": "1b945a7d3d75c06d612cf1f699891d5da501ee7319f03c359ca67249afdbb4e7",
    },
}


def verify(path, expected):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    if digest.hexdigest() != expected:
        raise SystemExit(f"{path}: SHA-256 mismatch ({digest.hexdigest()})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=[*ASSETS, "all"])
    parser.add_argument("--verify-only", action="store_true")
    args = parser.parse_args()
    for platform in ASSETS if args.platform == "all" else [args.platform]:
        for relative, expected in ASSETS[platform].items():
            path = ROOT / relative
            if path.is_file():
                verify(path, expected)
            elif args.verify_only:
                raise SystemExit(f"{path}: missing")
            else:
                path.parent.mkdir(parents=True, exist_ok=True)
                with tempfile.TemporaryDirectory(dir=path.parent) as directory:
                    staged = Path(directory) / path.name
                    urlretrieve(f"{BASE}/{path.name}", staged)
                    verify(staged, expected)
                    staged.rename(path)
            print(f"{relative}: OK {expected}")


if __name__ == "__main__":
    main()
