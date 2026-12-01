"""Check packaged speech assets and ARM64 libraries, without installing the app.

python agent/native/tools/check_voice_package.py --platform android|harmony --report <json>
APK signature/ZIP alignment are checked separately with SDK apksigner/zipalign.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zipfile

ROOT = Path(__file__).resolve().parents[3]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def elf_details(data):
    if data[:6] != b'\x7fELF\x02\x01' or struct.unpack_from('<H', data, 18)[0] != 183:
        raise ValueError('Expected little-endian ELF64 AArch64')
    phoff = struct.unpack_from('<Q', data, 32)[0]
    phsize, phcount = struct.unpack_from('<HH', data, 54)
    headers = [struct.unpack_from('<IIQQQQQQ', data, phoff + i * phsize) for i in range(phcount)]
    loads = [p for p in headers if p[0] == 1]
    dynamic = next(p for p in headers if p[0] == 2)
    entries = []
    for pos in range(dynamic[2], dynamic[2] + dynamic[5], 16):
        tag, value = struct.unpack_from('<qQ', data, pos)
        if tag == 0:
            break
        entries.append((tag, value))
    address = next(value for tag, value in entries if tag == 5)
    segment = next(p for p in loads if p[3] <= address < p[3] + p[5])
    strings = segment[2] + address - segment[3]
    needed = []
    for tag, value in entries:
        if tag == 1:
            start = strings + value
            needed.append(data[start:data.index(b'\0', start)].decode('utf-8'))
    return {'architecture': 'AArch64', 'load_alignments': [p[7] for p in loads],
            'load_offsets_congruent_16kb': all((p[3] - p[2]) % 16384 == 0 for p in loads),
            'needed': needed}


def check(platform, package):
    android = platform == 'android'
    asset_prefix = 'assets/voice/' if android else 'resources/rawfile/voice/'
    library_prefix = 'lib/arm64-v8a/' if android else 'libs/arm64-v8a/'
    model_root = ROOT / ('apps/android/app/src/main/assets/voice' if android else
                         'apps/harmony/entry/src/main/resources/rawfile/voice')
    library_root = ROOT / ('apps/android/app/build/intermediates/stripped_native_libs/debug/'
                           'stripDebugDebugSymbols/out/lib/arm64-v8a' if android else
                           'apps/harmony/entry/libs/arm64-v8a')
    with zipfile.ZipFile(package) as bundle:
        names = bundle.namelist()
        if len(names) != len(set(names)):
            raise ValueError('Duplicate ZIP members')
        manifest_bytes = bundle.read(asset_prefix + 'manifest.json')
        if manifest_bytes != (model_root / 'manifest.json').read_bytes():
            raise ValueError('Packaged manifest differs from prepared assets')
        manifest = json.loads(manifest_bytes)
        if manifest['sherpa_version'] != '2.0.3':
            raise ValueError('Unexpected runtime version')
        files = []
        for entry in manifest['files']:
            name = entry['path']
            if name.startswith('/') or '..' in name or '\\' in name:
                raise ValueError('Invalid manifest path')
            data = bundle.read(asset_prefix + name)
            if len(data) != entry['bytes'] or sha256(data) != entry['sha256']:
                raise ValueError('Resource integrity failure: ' + name)
            files.append(entry)
        expected = {asset_prefix + f['path'] for f in files} | {asset_prefix + 'manifest.json'}
        actual = {name for name in names if name.startswith(asset_prefix) and not name.endswith('/')}
        if actual != expected or asset_prefix + 'tts/model.onnx' in names:
            raise ValueError('Extra/obsolete or missing speech resources')
        required = {'licenses/sherpa-onnx-LICENSE.txt', 'licenses/onnxruntime-LICENSE.txt', 'tts/MODEL_CARD'}
        if not required.issubset({f['path'] for f in files}):
            raise ValueError('Missing license/model card')
        libraries = {}
        for name in names:
            if not name.startswith(library_prefix) or not name.endswith('.so'):
                continue
            data = bundle.read(name)
            details = elf_details(data)
            if android and (min(details['load_alignments']) < 16384 or
                            not details['load_offsets_congruent_16kb']):
                raise ValueError('ELF not 16KB aligned: ' + name)
            libraries[Path(name).name] = {'bytes': len(data), 'sha256': sha256(data), **details}
        system = {'libc.so', 'libm.so', 'libdl.so', 'liblog.so', 'libandroid.so'} if android else {
            'libc.so', 'libhilog_ndk.z.so', 'librawfile.z.so'}
        for name in ('libsherpa-onnx-c-api.so', 'libonnxruntime.so'):
            entry = libraries[name]
            if entry['sha256'] != sha256((library_root / name).read_bytes()):
                raise ValueError('Packaged library differs from build input: ' + name)
            missing = set(entry['needed']) - libraries.keys() - system
            if missing:
                raise ValueError('Unresolved runtime dependencies: ' + str(missing))
        return {'platform': platform, 'package': package.relative_to(ROOT).as_posix(),
                'package_bytes': package.stat().st_size, 'package_sha256': sha256(package.read_bytes()),
                'resource_files': len(files), 'resource_bytes': sum(f['bytes'] for f in files),
                'manifest_sha256': sha256(manifest_bytes), 'all_resource_hashes_match': True,
                'no_extra_or_obsolete_speech_resources': True, 'licenses_and_model_card_present': True,
                'runtime_libraries_match_build_inputs': True, 'runtime_dependencies_resolved': True,
                'android_all_elf_loads_16kb_aligned': True if android else None,
                'library_comparison': 'Gradle stripped build inputs' if android else 'prepared runtime libraries',
                'libraries': libraries, 'files': files, 'result': 'PASS',
                'boundary': 'Package inspection only; signature/ZIP alignment separate; no real-device claim'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', choices=('android', 'harmony'), required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    relative = ('apps/android/app/build/outputs/apk/debug/app-debug.apk' if args.platform == 'android' else
                'apps/harmony/entry/build/default/outputs/default/entry-default-unsigned.hap')
    result = check(args.platform, ROOT / relative)
    args.report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(f"PASS {args.platform}: {result['resource_files']} resource hashes, "
          f"{len(result['libraries'])} ARM64 libraries; SHA256 {result['package_sha256']}")


if __name__ == '__main__':
    main()
