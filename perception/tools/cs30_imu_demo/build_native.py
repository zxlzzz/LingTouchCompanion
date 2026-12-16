"""Build the desktop bridge with CMake on Windows."""
import subprocess
from pathlib import Path

if __name__ == '__main__':
    root = Path(__file__).resolve().parent
    build = root / '.build/native'
    subprocess.run(['cmake', '-S', root, '-B', build, '-DCMAKE_BUILD_TYPE=Release',
                    '-DCMAKE_TRY_COMPILE_CONFIGURATION=Release'], check=True)
    subprocess.run(['cmake', '--build', build, '--config', 'Release', '--target', 'level_bridge'], check=True)
