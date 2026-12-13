# Stage a self-contained Overlay Reverb source snapshot for the Kaggle
# sanitizer kernel (TSan + RTSan).
$here = $PSScriptRoot
$opk = Split-Path -Parent (Split-Path -Parent $here)
$dataset = Join-Path $here 'dataset'

Remove-Item $dataset -Recurse -Force -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force `
    "$dataset\include", "$dataset\src", "$dataset\plugin", "$dataset\synth_foundation" | Out-Null

Copy-Item "$opk\include\opk" "$dataset\include\" -Recurse -Force
Copy-Item "$opk\src\*" "$dataset\src\" -Force
Copy-Item "$opk\plugins\overlay-reverb\src\OverlayReverbPlugin.h" "$dataset\plugin\" -Force
Copy-Item "$opk\plugins\overlay-reverb\src\dsp" "$dataset\plugin\dsp" -Recurse -Force
Copy-Item "$opk\plugins\overlay-reverb\generated\opk_params.generated.h" "$dataset\plugin\" -Force
Copy-Item "E:\VST PLUGINS\shared\synth-foundation\include\synth_foundation\*" `
    "$dataset\synth_foundation\" -Recurse -Force

Copy-Item (Join-Path $here 'stress.cpp') $dataset -Force
Copy-Item (Join-Path $here 'dataset-metadata.json') $dataset -Force

Write-Host "staged sanitizer dataset at $dataset"
