"""OPK convolution benchmark on Kaggle's Linux CPU.

Builds the self-contained bench three ways and fails the run if any fails:
  - release, SSE2 path
  - release, AVX2+FMA path (runtime dispatch)
  - ASan + UBSan (memory/UB evidence for the realtime DSP)
"""
import glob
import os
import shutil
import subprocess
import sys
import zipfile

# Kaggle mounts datasets differently across environments
# (/kaggle/input/<slug> or /kaggle/input/datasets/<owner>/<slug>): find ours
# by its bench.cpp.
matches = sorted(glob.glob('/kaggle/input/**/bench.cpp', recursive=True))
INPUT = os.path.dirname(matches[0]) if matches else None
if INPUT is None:
    entries = os.listdir('/kaggle/input') if os.path.isdir('/kaggle/input') else '(no /kaggle/input)'
    sys.exit(f'dataset not found under /kaggle/input: {entries}')

WORK = '/kaggle/working'
DATASET = os.path.join(WORK, 'src')
shutil.copytree(INPUT, DATASET, dirs_exist_ok=True)

# Kaggle may mount the dsp folder zipped; extract it next to bench.cpp.
dsp_zip = os.path.join(DATASET, 'dsp.zip')
if os.path.exists(dsp_zip) and not os.path.isdir(os.path.join(DATASET, 'dsp')):
    with zipfile.ZipFile(dsp_zip) as archive:
        archive.extractall(DATASET)

BUILD = os.path.join(WORK, 'build')
os.makedirs(BUILD, exist_ok=True)

BENCH = os.path.join(DATASET, 'bench.cpp')
MAC = os.path.join(DATASET, 'dsp', 'ConvolutionMac.cpp')
MAC_AVX2 = os.path.join(DATASET, 'dsp', 'ConvolutionMacAvx2.cpp')

if not os.path.exists(BENCH) or not os.path.exists(MAC):
    sys.exit(f'missing sources: bench={os.path.exists(BENCH)} mac={os.path.exists(MAC)}')


def run(label, flags, sources, exe, env=None):
    command = ['g++', '-std=c++17', *flags, '-I', DATASET, *sources, '-o', exe]
    print('$', ' '.join(command), flush=True)
    subprocess.run(command, check=True)
    print(f'--- {label} ---', flush=True)
    result = subprocess.run([exe], text=True, capture_output=True, env={**os.environ, **(env or {})})
    print(result.stdout, result.stderr, flush=True)
    if result.returncode != 0:
        sys.exit(f'{label} failed with exit {result.returncode}')


run('release (runtime dispatch)', ['-O2', '-DNDEBUG'], [BENCH, MAC],
    os.path.join(BUILD, 'bench_release'))

avx2_sources = [BENCH, MAC, MAC_AVX2] if os.path.exists(MAC_AVX2) else [BENCH, MAC]
run('release AVX2+FMA', ['-O2', '-DNDEBUG', '-mavx2', '-mfma', '-DOVERLAY_HAVE_AVX2'],
    avx2_sources, os.path.join(BUILD, 'bench_avx2'))

run('asan+ubsan', ['-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer'],
    [BENCH, MAC], os.path.join(BUILD, 'bench_asan'),
    env={'ASAN_OPTIONS': 'detect_leaks=0'})

print('ALL OK', flush=True)
