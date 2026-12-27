#!/usr/bin/env python3
"""Build the clipboard engine and its JNI bridge for this computer.

The tests in test/unit then run whole flows of clipboard sync without a phone:

    python3 test/build_host.py && ./gradlew :app:testDebugUnitTest

Without this library they are skipped. OpenSSL 3 is found with OPENSSL_ROOT or
pkg-config; the other packages are those of the app, so build that first.
"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import platform
import subprocess
import sys

ANDROID = Path(__file__).resolve().parents[1]
ROOT = ANDROID.parents[1]
OUTPUT = ANDROID / 'app/build/host'


def package(name, header):
    found = sorted((ANDROID / f'.native/packages/{name[0]}/{name}').glob(f'*/*/include/{header}'))
    if not found:
        raise SystemExit('Build the Android app first to fetch its native packages.')
    return found[0].parents[len(Path(header).parts) - 1]


def openssl():
    root = os.environ.get('OPENSSL_ROOT')
    if root:
        return [f'-I{root}/include'], [f'-L{root}/lib', '-lssl', '-lcrypto']
    query = ['pkg-config', '--static', 'openssl']
    return (subprocess.check_output(query + ['--cflags'], text=True).split(),
            subprocess.check_output(query + ['--libs'], text=True).split())


def main():
    java = os.environ.get('JAVA_HOME')
    if not java or not Path(java, 'include/jni.h').is_file():
        raise SystemExit('Set JAVA_HOME to a JDK with include/jni.h. The one inside Android Studio has none.')
    mac = platform.system() == 'Darwin'
    includes, libraries = openssl()
    compiler = os.environ.get('CXX', 'c++')
    flags = ['-std=c++17', '-O1', '-g', '-fPIC', '-DASIO_STANDALONE', *includes,
             f'-I{java}/include', f'-I{java}/include/{"darwin" if mac else "linux"}',
             f'-I{package("nlohmann_json", "nlohmann/json.hpp")}', f'-I{package("asio", "asio.hpp")}',
             f'-I{ROOT}/libs/clipsync/include', f'-I{ROOT}/libs/controller/include',
             f'-I{ROOT}/libs/wire/include', f'-I{ROOT}/apps/desktop/src/common',
             f'-I{ANDROID}/test/host']
    # The bridge uses Android's names for these.
    flags += ['-Dst_mtim=st_mtimespec', '-Dpread64=pread', '-Doff64_t=off_t'] if mac else ['-D_LARGEFILE64_SOURCE']
    sources = [*sorted((ROOT / 'libs/clipsync/src').glob('*.cpp')),
               ROOT / 'libs/controller/src/mobile_device_trust.cpp',
               ROOT / 'apps/desktop/src/common/private_file.cpp',
               ANDROID / 'native/clip_bridge.cpp', ANDROID / 'test/host/session_identity.cpp']
    OUTPUT.mkdir(parents=True, exist_ok=True)

    def compile_one(source):
        target = OUTPUT / (source.stem + '.o')
        subprocess.run([compiler, *flags, '-c', str(source), '-o', str(target)], check=True)
        return str(target)

    with ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_one, sources))
    library = OUTPUT / ('libcrossdesk_android.dylib' if mac else 'libcrossdesk_android.so')
    frameworks = ['-framework', 'CoreFoundation', '-framework', 'CoreServices', '-framework', 'Security'] if mac else []
    subprocess.run([compiler, '-shared', *objects, *libraries, *frameworks, '-o', str(library)], check=True)
    print(library)


if __name__ == '__main__':
    sys.exit(main())
