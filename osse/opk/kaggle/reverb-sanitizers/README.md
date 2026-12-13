# Kaggle reverb sanitizers

Runs Overlay Reverb's concurrency stress (automation + state load/save while
processing) under TSan and, when the image's Clang supports it, RTSan.

```powershell
powershell -File kaggle/reverb-sanitizers/sync.ps1
kaggle datasets create -p kaggle/reverb-sanitizers/dataset -r zip   # first time
kaggle kernels push -p kaggle/reverb-sanitizers/kernel
kaggle kernels output terrenceperry/opk-reverb-sanitizers-kernel -p kaggle/reverb-sanitizers/output
```

Both artifacts are private.
