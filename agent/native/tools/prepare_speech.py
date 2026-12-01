"""Install pinned speech assets. Downloads only during this explicit setup step.

Usage: python agent/native/tools/prepare_speech.py --platform windows|android|harmony
Model/runtime archives remain in agent/native/.deps (ignored by Git).
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tarfile
import urllib.request

NATIVE = Path(__file__).resolve().parents[1]
ROOT = NATIVE.parents[1]
ASR = 'sherpa-onnx-streaming-zipformer-zh-14M-2023-02-23-mobile'
TTS = 'vits-piper-zh_CN-xiao_ya-medium-int8'
RUNTIMES = {
    'windows': 'sherpa-onnx-v2.0.3-win-x64-shared-MD-Release',
    'android': 'sherpa-onnx-v2.0.3-android',
    'harmony': 'sherpa-onnx-v2.0.3-ohos-arm64-v8a',
}
ASSETS = {
    ASR: ('asr-models', 'd394cab72b17f788b8b09ffc610f5f070e610fecf022eedca2eae9e38be4f20a'),
    TTS: ('tts-models', 'eab027e194e70289233cf12308373611fa4e2e96ef2d97354ef433ab663d831f'),
    RUNTIMES['windows']: ('v2.0.3', 'dd1eea0b1f88733aefebd8397412b7f17d00fa1d44140f4c69d11f060c0156d5'),
    RUNTIMES['android']: ('v2.0.3', '2a30b222abae6d5cf544df4a1c27944279449c25dbb9c755097189cb45db1df0'),
    RUNTIMES['harmony']: ('v2.0.3', 'a5bd1d95aa7f4965807ae2084ad6acaac999d08fb9c55d969423a776de093083'),
}

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

def unpack(name):
    deps = NATIVE / '.deps'
    deps.mkdir(exist_ok=True)
    tag, expected = ASSETS[name]
    archive = deps / (name + '.tar.bz2')
    url = f'https://github.com/k2-fsa/sherpa-onnx/releases/download/{tag}/{archive.name}'
    if not archive.exists():
        print('Downloading', archive.name, flush=True)
        temporary = archive.with_suffix('.download')
        request = urllib.request.Request(url, headers={'User-Agent': 'LingTouch-speech-setup'})
        with urllib.request.urlopen(request, timeout=90) as source, temporary.open('wb') as target:
            shutil.copyfileobj(source, target)
        if digest(temporary) != expected:
            temporary.unlink()
            raise RuntimeError(f'Checksum mismatch: {archive.name}')
        temporary.replace(archive)
    if digest(archive) != expected:
        raise RuntimeError(f'Checksum mismatch: {archive.name}; remove the bad archive and retry')
    destination = deps / ('unpacked-' + name)
    destination.mkdir(exist_ok=True)
    with tarfile.open(archive, 'r:bz2') as bundle:
        # data filter rejects escapes, device nodes and dangerous symlinks.
        bundle.extractall(destination, filter='data')
    return destination

def copy(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    if source.is_dir():
        shutil.copytree(source, destination, dirs_exist_ok=True)
    else:
        shutil.copy2(source, destination)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', choices=RUNTIMES, required=True)
    args = parser.parse_args()
    asr = unpack(ASR) / ASR
    tts = unpack(TTS) / TTS
    runtime = unpack(RUNTIMES[args.platform])
    if args.platform == 'windows':
        models = NATIVE / '.runtime' / 'voice'
        libraries = runtime / RUNTIMES['windows'] / 'lib'
    elif args.platform == 'android':
        models = ROOT / 'apps/android/app/src/main/assets/voice'
        libraries = ROOT / 'apps/android/app/src/main/jniLibs/arm64-v8a'
        for filename in ('libonnxruntime.so', 'libsherpa-onnx-c-api.so'):
            copy(runtime / 'jniLibs/arm64-v8a' / filename, libraries / filename)
    else:
        models = ROOT / 'apps/harmony/entry/src/main/resources/rawfile/voice'
        libraries = ROOT / 'apps/harmony/entry/libs/arm64-v8a'
        for filename in ('libonnxruntime.so', 'libsherpa-onnx-c-api.so'):
            copy(runtime / RUNTIMES['harmony'] / 'lib' / filename, libraries / filename)
    entries = {
        'asr.encoder': f'asr/encoder-epoch-99-avg-1.int8.onnx',
        'asr.decoder': f'asr/decoder-epoch-99-avg-1.onnx',
        'asr.joiner': f'asr/joiner-epoch-99-avg-1.int8.onnx',
        'asr.tokens': 'asr/tokens.txt',
        'tts.model': 'tts/zh_CN-xiao_ya-medium.onnx',
        'tts.tokens': 'tts/tokens.txt',
        'tts.lexicon': 'tts/lexicon.txt',
    }
    if args.platform == 'windows':
        entries['library'] = (libraries / 'sherpa-onnx-c-api.dll').as_posix()
    managed = set()
    def install(source, destination):
        copy(source, destination)
        paths = source.rglob('*') if source.is_dir() else [source]
        for item in paths:
            if item.is_file():
                target = destination / item.relative_to(source) if source.is_dir() else destination
                managed.add(target.relative_to(models).as_posix())
    for value in list(entries.values()):
        if value.startswith('asr/'):
            install(asr / Path(value).name, models / value)
    install(tts, models / 'tts')
    for filename in ('notes.md', 'README.md'):
        if (asr / filename).exists():
            install(asr / filename, models / 'asr' / filename)
    install(NATIVE / 'third_party/sherpa-onnx/LICENSE', models / 'licenses/sherpa-onnx-LICENSE.txt')
    install(NATIVE / 'third_party/onnxruntime/LICENSE', models / 'licenses/onnxruntime-LICENSE.txt')
    # Remove only files owned by the prior manifest, never arbitrary user files.
    prior_manifest = models / 'manifest.json'
    if prior_manifest.exists():
        previous = json.loads(prior_manifest.read_text(encoding='utf-8'))
        for entry in previous.get('files', []):
            candidate = (models / entry['path']).resolve()
            if not candidate.is_relative_to(models.resolve()):
                raise RuntimeError('Invalid previous model manifest path')
            if entry['path'] not in managed and entry['path'] != 'speech.conf' and candidate.is_file():
                candidate.unlink()
    (models / 'speech.conf').write_text(''.join(f'{k} = {v}\n' for k, v in entries.items()), encoding='utf-8')
    managed.add('speech.conf')
    files = [{'path': name, 'bytes': (models/name).stat().st_size, 'sha256': digest(models/name)}
             for name in sorted(managed)]
    manifest = {'sherpa_version': '2.0.3', 'asr': ASR, 'tts': TTS, 'files': files}
    (models / 'manifest.json').write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps({'platform': args.platform, 'models': str(models), 'libraries': str(libraries),
                      'total_model_bytes': sum(f['bytes'] for f in files)}, ensure_ascii=False))

if __name__ == '__main__':
    main()
