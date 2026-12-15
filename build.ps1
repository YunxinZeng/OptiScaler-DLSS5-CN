param([switch]$UseExistingPayload,[string]$Python="python")
$ErrorActionPreference="Stop"
Set-Location -LiteralPath $PSScriptRoot
function Assert-Success {if ($LASTEXITCODE -ne 0){throw "Command failed ($LASTEXITCODE)"}}
if (-not $UseExistingPayload) {
    git submodule update --init --recursive --depth 1
    Assert-Success
    $rev=(git -C upstream rev-parse HEAD)
    if ($rev -ne "fc702f8ca22f97b01bd6a02f3386bffb3484fc35"){throw "Unexpected upstream revision"}
    $vswhere="${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $msbuild=& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (!$msbuild) {throw "Install Visual Studio 2022 C++ x64 Build Tools"}
    if (Test-Path native){throw "Use a clean build folder (native already exists)"}
    git clone --no-hardlinks --no-checkout upstream native
    Assert-Success
    git -C native checkout --detach $rev
    Assert-Success
    Copy-Item upstream/external/* native/external -Recurse -Force
    Copy-Item overlay/OptiScaler/* native/OptiScaler -Recurse -Force
    $env:CL="/utf-8 /MP8"
    $env:_CL_="/Z7"
    $env:LINK="/PDBALTPATH:%_PDB%"
    & $msbuild native/OptiScaler.sln /m:1 /nr:false /p:Configuration=Release /p:Platform=x64 /p:PostBuildEventUseInBuild=false /p:TrackFileAccess=false /t:OptiScaler /v:minimal
    Assert-Success
    & $msbuild native/OptiScaler/dlssnr/forwarder/dlssnr_forwarder.vcxproj /m:1 /nr:false /p:Configuration=Release /p:Platform=x64 /v:minimal
    Assert-Success
    New-Item -Force -ItemType Directory payload|Out-Null
    Copy-Item native/x64/Release/OptiScaler.dll,native/OptiScaler/dlssnr/forwarder/x64/Release/a/nvngx.dll_dlssnr.dll,native/OptiScaler.ini payload
}
foreach($file in "OptiScaler.dll","nvngx.dll_dlssnr.dll","OptiScaler.ini"){
    if (!(Test-Path "payload/$file" -PathType Leaf)){throw "Missing $file"}
}
if (Get-ChildItem -Force -Recurse payload -Filter nvngx_dlssnr.dll){throw "Do not distribute NVIDIA models"}
& $Python -m PyInstaller --noconfirm --clean --onefile --windowed --name OptiScaler-CN-x64 --icon desktop/brand.ico --paths deploy --add-data 'payload/OptiScaler.dll;payload' --add-data 'payload/nvngx.dll_dlssnr.dll;payload' --add-data 'payload/OptiScaler.ini;payload' --add-data 'Licenses;payload/Licenses' --add-data 'LICENSE;payload' desktop/main.py
Assert-Success
Get-FileHash dist/OptiScaler-CN-x64.exe

