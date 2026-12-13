# Refresh the DSP snapshot uploaded to Kaggle from the live plugin sources.
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$src = Join-Path $root 'plugins\overlay-reverb\src\dsp'
$dst = Join-Path $PSScriptRoot 'dataset\dsp'
New-Item -ItemType Directory -Force $dst | Out-Null
foreach ($file in @('Fft.h', 'Convolution.h', 'ConvolutionMac.h', 'ConvolutionMac.cpp', 'ConvolutionMacAvx2.cpp')) {
    Copy-Item (Join-Path $src $file) (Join-Path $dst $file) -Force
}
Write-Host "synced dsp snapshot to $dst"
