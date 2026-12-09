"""Build Welder's pinned static OpenColorIO dependency natively on Windows.

Put CMake, Ninja and the same LLVM-MinGW compiler used for Welder on PATH.
Usage: python tools/build_ocio_windows.py build/deps/src build/deps/ocio-win
Then configure Welder with -DSTRATA_OCIO_DIR=<install directory>.
No machine-specific paths or administrator installation are required.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import urllib.request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('install', type=Path)
    parser.add_argument('--jobs', type=int, default=min(8, max(1, (os.cpu_count() or 2)-1)))
    args = parser.parse_args()
    source, install = args.source.resolve(), args.install.resolve()
    root = Path(__file__).resolve().parents[1]
    source.mkdir(parents=True, exist_ok=True)
    install.mkdir(parents=True, exist_ok=True)
    build = install/'build'
    build.mkdir(exist_ok=True)
    cmake, cc, cxx, ar = [shutil.which(tool) for tool in ('cmake', 'clang', 'clang++', 'llvm-ar')]
    if not all((cmake, cc, cxx, ar, shutil.which('ninja'))):
        parser.error('CMake, Ninja, clang, clang++ and llvm-ar must be on PATH')
    dependencies = [
        ('AcademySoftwareFoundation/OpenColorIO', 'v2.5.2', 'OpenColorIO'),
        ('jbeder/yaml-cpp', '0.8.0', 'yaml-cpp'),
        ('libexpat/libexpat', 'R_2_6_4', 'libexpat'),
        ('imageworks/pystring', 'v1.1.4', 'pystring'),
        ('madler/zlib', 'v1.3.1', 'zlib'),
        ('zlib-ng/minizip-ng', '4.0.7', 'minizip-ng'),
    ]
    for repository, tag, name in dependencies:
        dest = source/name
        if (dest/'.welder-source-tag').exists():
            if (dest/'.welder-source-tag').read_text() != tag:
                raise RuntimeError(f'{dest} contains a different dependency version')
            continue
        if dest.exists():
            raise RuntimeError(f'{dest} already exists without a completed source download')
        print(f'Downloading {name} {tag}', flush=True)
        archive = source/(name+'-'+tag+'.tar.gz')
        urllib.request.urlretrieve(f'https://codeload.github.com/{repository}/tar.gz/refs/tags/{tag}', archive)
        dest.mkdir()
        with tarfile.open(archive) as tar:
            members=tar.getmembers()
            prefix=members[0].name.split('/')[0]
            for member in members:
                parts=Path(member.name).parts
                if not parts or parts[0] != prefix: raise RuntimeError('Unexpected archive root')
                member.name='/'.join(parts[1:])
                if member.name: tar.extract(member, dest, filter='data')
        (dest/'.welder-source-tag').write_text(tag)
    common = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
              f'-DCMAKE_C_COMPILER={cc}', f'-DCMAKE_CXX_COMPILER={cxx}',
              f'-DCMAKE_INSTALL_PREFIX={install.as_posix()}', f'-DCMAKE_PREFIX_PATH={install.as_posix()}',
              '-DBUILD_SHARED_LIBS=OFF', '-DCMAKE_INSTALL_LIBDIR=lib', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON']
    def run(name, commands):
        logfile=build/(name+'.log')
        with logfile.open('w') as log:
            for command in commands:
                result=subprocess.run([str(arg) for arg in command], stdout=log, stderr=subprocess.STDOUT)
                if result.returncode:
                    log.flush()
                    print('\n'.join(logfile.read_text(errors='replace').splitlines()[-55:]), flush=True)
                    raise RuntimeError(f'{name} failed; see {logfile}')
    def library(name, path, *options):
        done=build/(name+'.done')
        if done.exists(): print(name+' already built', flush=True); return
        print('Building '+name, flush=True)
        run(name, [[cmake,'-S',path,'-B',build/name,*common,*options],
                   [cmake,'--build',build/name,'--parallel',args.jobs], [cmake,'--install',build/name]])
        done.touch()
    library('zlib', source/'zlib', '-DZLIB_BUILD_EXAMPLES=OFF')
    # zlib installs both forms. OCIO and Welder must use its static archive.
    shutil.copy2(install/'lib/libzlibstatic.a', install/'lib/libz.a')
    library('expat',source/'libexpat/expat','-DEXPAT_BUILD_TOOLS=OFF','-DEXPAT_BUILD_EXAMPLES=OFF',
            '-DEXPAT_BUILD_TESTS=OFF','-DEXPAT_BUILD_DOCS=OFF','-DEXPAT_SHARED_LIBS=OFF','-DEXPAT_BUILD_FUZZERS=OFF')
    library('yaml-cpp',source/'yaml-cpp','-DYAML_CPP_BUILD_TESTS=OFF','-DYAML_CPP_BUILD_TOOLS=OFF',
            '-DYAML_CPP_BUILD_CONTRIB=OFF','-DYAML_BUILD_SHARED_LIBS=OFF')
    library('imath',root/'third_party/imath','-DBUILD_TESTING=OFF','-DIMATH_INSTALL_PKG_CONFIG=OFF','-DIMATH_LIB_SUFFIX=')
    library('minizip-ng',source/'minizip-ng',*[f'-DMZ_{flag}=OFF' for flag in
            ('OPENSSL','LIBBSD','BUILD_TESTS','COMPAT','BZIP2','LZMA','LIBCOMP','ZSTD','PKCRYPT','WZAES','SIGNING','ICONV','FETCH_LIBS','FORCE_FETCH_LIBS')],
            '-DMZ_ZLIB=ON',f'-DZLIB_ROOT={install.as_posix()}',f'-DZLIB_LIBRARY={(install/"lib/libz.a").as_posix()}')
    print('Building pystring',flush=True)
    (install/'include/pystring').mkdir(exist_ok=True)
    shutil.copy2(source/'pystring/pystring.h', install/'include/pystring/pystring.h')
    obj=build/'pystring.o'
    run('pystring',[[cxx,'-O2','-std=c++17','-c',source/'pystring/pystring.cpp','-o',obj],
                    [ar,'rcs',install/'lib/libpystring.a',obj]])
    # LLVM-MinGW needs filesystem::path for the upstream Unicode ifstream call.
    file=source/'OpenColorIO/src/OpenColorIO/transforms/FileTransform.cpp'
    text=file.read_text()
    if 'std::filesystem::path(Platform::filenameToUTF' not in text:
        import re
        text=re.sub(r'new std::ifstream\(\s*Platform::filenameToUTF\(filepath\), mode\)',
                    'new std::ifstream(std::filesystem::path(Platform::filenameToUTF(filepath)), mode)',text)
        if '#include <filesystem>' not in text: text='#include <filesystem>\n'+text
        file.write_text(text)
    library('ocio',source/'OpenColorIO',*[f'-DOCIO_BUILD_{name}=OFF' for name in
            ('APPS','TESTS','GPU_TESTS','PYTHON','DOCS','OPENFX')],'-DOCIO_INSTALL_EXT_PACKAGES=NONE',
            '-DOCIO_USE_SOVERSION=OFF','-DOCIO_USE_WINDOWS_UNICODE=ON',
            f'-Dpystring_ROOT={install.as_posix()}',f'-Dpystring_INCLUDE_DIR={(install/"include/pystring").as_posix()}',
            f'-Dpystring_LIBRARY={(install/"lib/libpystring.a").as_posix()}',
            f'-DZLIB_INCLUDE_DIR={(install/"include").as_posix()}',f'-DZLIB_LIBRARY={(install/"lib/libz.a").as_posix()}',
            f'-Dminizip-ng_ROOT={install.as_posix()}','-Dminizip-ng_STATIC_LIBRARY=ON',
            f'-Dyaml-cpp_ROOT={install.as_posix()}',f'-Dexpat_ROOT={install.as_posix()}',f'-DImath_ROOT={install.as_posix()}',
            f'-DZLIB_ROOT={install.as_posix()}','-DZLIB_USE_STATIC_LIBS=ON',
            '-DOCIO_BUILD_ENABLE_OPTIMIZATIONS_AVX=OFF','-DOCIO_BUILD_ENABLE_OPTIMIZATIONS_F16C=OFF')
    print(f'OpenColorIO installed in {install}',flush=True)

if __name__=='__main__':
    main()
