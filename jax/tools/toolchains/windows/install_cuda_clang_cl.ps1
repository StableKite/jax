# Copyright 2026 The JAX Authors.
# Licensed under the Apache License, Version 2.0.

param(
    [Parameter(Mandatory)][string]$Destination,
    [Parameter(Mandatory)][string]$VisualStudio,
    [Parameter(Mandatory)][string]$MsvcVersion,
    [Parameter(Mandatory)][string]$Llvm,
    [Parameter(Mandatory)][string]$Cuda
)
$ErrorActionPreference = 'Stop'

$hostBin = "$VisualStudio/VC/Tools/MSVC/$MsvcVersion/bin/Hostx64/x64"
$clang = "$Llvm/bin/clang-cl.exe"
$nvcc = "$Cuda/bin/nvcc.exe"
foreach ($required in @("$hostBin/cl.exe", $clang, $nvcc, "$Llvm/lib/clang")) {
    if (!(Test-Path -LiteralPath $required)) { throw "Required tool or resource missing at $required" }
}

Import-Module "$VisualStudio/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $VisualStudio -SkipAutomaticLocation `
    -DevCmdArguments "-arch=x64 -host_arch=x64 -vcvars_ver=$MsvcVersion"
if ($env:VCToolsVersion -ne $MsvcVersion) { throw 'MSVC did not select the specified toolset' }

$bin = "$Destination/bin"
New-Item -ItemType Directory -Force $bin | Out-Null
if (!(Test-Path -LiteralPath "$Destination/lib")) {
    New-Item -ItemType Junction -Path "$Destination/lib" -Target "$Llvm/lib" | Out-Null
}
foreach ($tool in 'lld-link.exe', 'llvm-lib.exe') {
    if (!(Test-Path -LiteralPath "$bin/$tool")) {
        Copy-Item -LiteralPath "$Llvm/bin/$tool" -Destination "$bin/$tool"
    }
}

$driver = "$bin/clang-cl.exe"
& "$hostBin/cl.exe" /nologo /std:c++20 /EHsc /O2 /MT "/Fo$bin/cuda_clang_cl.obj" "/Fe$driver" `
    "$PSScriptRoot/cuda_clang_cl.cc" shell32.lib
if ($LASTEXITCODE -ne 0) { throw 'Unable to compile the Windows CUDA launcher' }
$encoding = New-Object Text.UTF8Encoding($false)
$installedResources = & $clang -print-resource-dir
if ($LASTEXITCODE -ne 0 -or !$installedResources) { throw 'Clang did not report its resource directory' }
$versionDirectory = Split-Path -Leaf $installedResources
$resources = "$Destination/lib/clang/$versionDirectory"
if (!(Test-Path -LiteralPath "$resources/include")) { throw "Clang headers are missing at $resources" }
[IO.File]::WriteAllLines("$bin/cuda-clang-cl.paths", [string[]]@($clang, $nvcc, $hostBin, $resources), $encoding)
