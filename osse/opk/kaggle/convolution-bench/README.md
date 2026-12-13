# Kaggle convolution bench

Runs OPK's zero-latency partitioned convolution on Kaggle's Linux CPU: release,
AVX2+FMA, and ASan+UBSan builds. Used because this laptop is slow and Windows
has no working ASan for our toolchain.

## Layout

```
dataset/   private Kaggle dataset (source snapshot + bench.cpp)
kernel/    script kernel metadata + bench.py
sync.ps1   refresh the dsp snapshot from plugins/overlay-reverb
```

## Run

```powershell
# from opk/, with the kaggle CLI authenticated
powershell -File kaggle/convolution-bench/sync.ps1
kaggle datasets create -p kaggle/convolution-bench/dataset   # first time
# or: kaggle datasets version -p ... -m "update"
kaggle kernels push -p kaggle/convolution-bench/kernel
kaggle kernels status terrenceperry/opk-convolution-bench
kaggle kernels output terrenceperry/opk-convolution-bench -p kaggle/convolution-bench/output
```

Both artifacts are **private**: the dataset carries OPK source that is not
published.
