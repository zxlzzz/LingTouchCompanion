"""Build the exact native finder as a desktop CLI, including GCC 6 host compatibility.

The compatibility headers live only in build/find-host; Harmony uses its SDK's C++17.
Configuration assignments are generated from the same canonical .conf as CMake.
"""
import argparse
import re
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

def build(compiler=None):
    compiler = compiler or shutil.which('g++') or shutil.which('clang++')
    if not compiler: raise SystemExit('Install a C++17 compiler (GCC, Clang, or use core CMake with MSVC).')
    out = ROOT/'build/find-host'; out.mkdir(parents=True, exist_ok=True)
    flags=[]
    version=subprocess.check_output([compiler,'-dumpversion'],text=True).strip()
    if int(version.split('.')[0]) < 7 and 'g++' in Path(compiler).name:
        compat=out/'gcc6'; compat.mkdir(exist_ok=True)
        (compat/'optional').write_text('''#pragma once
#include <experimental/optional>
namespace std {
using experimental::nullopt;
template<class T> class optional:public experimental::optional<T> {
using B=experimental::optional<T>;
public: using B::B;
optional& operator=(const T& v){B::operator=(B(v));return *this;}
optional& operator=(T&& v){B::operator=(B(std::move(v)));return *this;}
optional& operator=(experimental::nullopt_t){B::operator=(experimental::nullopt);return *this;}
void reset(){B::operator=(experimental::nullopt);}
optional()=default;
bool has_value()const{return bool(*this);}
};
}
''')
        (compat/'string_view').write_text('#pragma once\n#include <experimental/string_view>\nnamespace std { using string_view=experimental::string_view; }\n')
        (compat/'algorithm_compat.h').write_text('''#include <algorithm>
namespace std { template<class T> const T& clamp(const T&v,const T&lo,const T&hi){return v<lo?lo:hi<v?hi:v;} }
''')
        flags=['-I'+str(compat),'-include',str(compat/'algorithm_compat.h')]
    assignments=[]
    for line in (ROOT/'core/config/lingtouch_defaults.conf').read_text(encoding='utf-8').splitlines():
        line=line.split('#')[0].strip()
        if not line: continue
        key,val=map(str.strip,line.split('=',1))
        if not val: continue
        if key=='FIND_USE_CLASS_OVERRIDES': key='find_use_class_overrides'
        elif key.startswith('FIND_BOTTLE_'): key='find_bottle.'+key[12:]
        elif key.startswith('FIND_CUP_'): key='find_cup.'+key[9:]
        elif key.startswith('FIND_'): key='find.'+key[5:]
        if key=='depth.meaning': val='DepthMeaning::kOpticalAxisZ' if val=='optical_z' else 'DepthMeaning::kRadialDistance'
        if key=='tactile.unknown_cell_policy': continue
        assignments.append(f'c.{key}={val};')
    (out/'defaults.cpp').write_text('#include "lingtouch/config.h"\nnamespace lingtouch { Result<Config> default_config(){Config c;\n'+'\n'.join(assignments)+'\nreturn Result<Config>::success(c);}}\n')
    sources=['core/tests/find_cli.cpp','core/src/find.cpp','perception/native/src/depth_geometry.cpp',
             'perception/native/src/ground_fit.cpp','perception/native/src/cs30_calibration.cpp']
    exe=out/('find_cli.exe' if __import__('os').name=='nt' else 'find_cli')
    command=[compiler,'-std=c++17','-O2','-ffp-contract=off','-fno-fast-math','-Wall','-Wextra',
             '-I'+str(ROOT/'core/include'),'-I'+str(ROOT/'perception/native/include'),*flags,
             *[str(ROOT/s) for s in sources],str(out/'defaults.cpp'),'-o',str(exe)]
    subprocess.run(command,check=True)
    return exe

if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('--compiler');a=p.parse_args();print(build(a.compiler))
