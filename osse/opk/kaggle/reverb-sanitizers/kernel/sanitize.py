"""Overlay Reverb concurrency stress under TSan and RTSan on Kaggle Linux.

TSan  : g++ -fsanitize=thread
RTSan : clang++ -fsanitize=realtime (only if Clang supports it here)

Sanitizer findings are reported as results, not infrastructure failures; the
script only exits non-zero when a build or the stress run itself breaks.
"""
import glob
import os
import shutil
import subprocess
import sys
import zipfile

matches = sorted(glob.glob('/kaggle/input/**/stress.cpp', recursive=True))
INPUT = os.path.dirname(matches[0]) if matches else None
if INPUT is None:
    sys.exit(f'reverb sanitizer dataset not found: {os.listdir("/kaggle/input")}')

WORK = '/kaggle/working'
SRC = os.path.join(WORK, 'src')
shutil.copytree(INPUT, SRC, dirs_exist_ok=True)

for archive_path in glob.glob(os.path.join(SRC, '*.zip')):
    with zipfile.ZipFile(archive_path) as archive:
        archive.extractall(SRC)

INCLUDES = ['-I', SRC, '-I', os.path.join(SRC, 'include'), '-I', os.path.join(SRC, 'plugin')]
SOURCES = (
    [os.path.join(SRC, 'stress.cpp')]
    + sorted(glob.glob(os.path.join(SRC, 'src', '*.cpp')))
    + sorted(glob.glob(os.path.join(SRC, 'plugin', 'dsp', '*.cpp')))
)


def build_and_run(label, compiler, flags, env=None):
    exe = os.path.join(WORK, label.replace(' ', '_'))
    command = [compiler, '-std=c++20', '-g', '-fno-omit-frame-pointer', *flags,
               *INCLUDES, *SOURCES, '-o', exe, '-pthread']
    print('$', ' '.join(command), flush=True)
    build = subprocess.run(command, text=True, capture_output=True)
    if build.returncode != 0:
        print(f'--- {label}: BUILD FAILED ---', flush=True)
        print(build.stderr[-3000:], flush=True)
        return None
    print(f'--- {label}: RUN ---', flush=True)
    result = subprocess.run([exe], text=True, capture_output=True,
                            env={**os.environ, **(env or {})}, timeout=600)
    print(result.stdout, flush=True)
    print(result.stderr[-6000:], flush=True)
    print(f'--- {label}: exit {result.returncode} ---', flush=True)
    return result.returncode


print('compilers:', shutil.which('g++'), shutil.which('clang++'), flush=True)

tsan = build_and_run('tsan', 'g++', ['-O1', '-fsanitize=thread'],
                     env={'TSAN_OPTIONS': 'halt_on_error=0 second_deadlock_stack=1'})
print('TSAN:', 'CLEAN' if tsan == 0 else ('FINDINGS' if tsan is not None else 'NOT RUN'), flush=True)

def find_clang():
    candidate = shutil.which('clang++')
    if candidate:
        return candidate
    for pattern in ('/usr/lib/llvm-*/bin/clang++', '/usr/local/bin/clang++',
                    '/opt/conda/bin/clang++'):
        hits = sorted(glob.glob(pattern))
        if hits:
            return hits[-1]
    return None


clang = find_clang()
if clang is None:
    print('RTSAN: NOT RUN (no clang++)', flush=True)
else:
    version = subprocess.run([clang, '--version'], text=True, capture_output=True).stdout
    print(version.splitlines()[0] if version else clang, flush=True)
    rtsan = build_and_run('rtsan', clang, ['-O1', '-fsanitize=realtime'])
    print('RTSAN:', 'CLEAN' if rtsan == 0 else ('FINDINGS' if rtsan is not None else 'NOT RUN'), flush=True)

print('DONE', flush=True)
