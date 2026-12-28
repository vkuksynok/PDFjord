# Builds PDFjord and puts a ready-to-run copy in .\dist
#   .\build.ps1              app only
#   .\build.ps1 -Tests       app and test programs
param(
    [string]$Qt = "C:\Qt\6.12.0\msvc2022_64",
    [string]$Ninja = "C:\Qt\Tools\Ninja\ninja.exe",
    [string]$BuildDir = "$PSScriptRoot\build\release",
    [string]$Dist = "$PSScriptRoot\dist",
    [switch]$Tests
)
$ErrorActionPreference = "Stop"

# Take over the Visual Studio compiler environment.
if (-not $env:VCINSTALLDIR) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
}

if (-not (Test-Path "$BuildDir\build.ninja")) {
    cmake -G Ninja "-DCMAKE_MAKE_PROGRAM=$Ninja" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$Qt" -S $PSScriptRoot -B $BuildDir
    if ($LASTEXITCODE) { throw "configure failed" }
}
$targets = @("PDFjord")
if ($Tests) { $targets += "engine_test", "window_test" }
cmake --build $BuildDir --target $targets
if ($LASTEXITCODE) { throw "build failed" }

# Only the files the app really uses: fewer files means a faster cold start.
# They go into the build folder as well, so that the program starts from there too.
foreach ($folder in $Dist, $BuildDir) {
    New-Item -ItemType Directory -Force "$folder\platforms" | Out-Null
    Copy-Item "$PSScriptRoot\third_party\pdfium\bin\pdfium.dll" $folder -Force
    foreach ($dll in "Qt6Core", "Qt6Gui", "Qt6Widgets") { Copy-Item "$Qt\bin\$dll.dll" $folder -Force }
    Copy-Item "$Qt\plugins\platforms\qwindows.dll" "$folder\platforms" -Force
}
Copy-Item "$BuildDir\PDFjord.exe" $Dist -Force

# The licenses ask for their texts to go wherever the program goes.
$Licenses = "$Dist\licenses"
New-Item -ItemType Directory -Force "$Licenses\pdfium" | Out-Null
Copy-Item "$PSScriptRoot\LICENSE" "$Dist\LICENSE.txt" -Force
Copy-Item "$PSScriptRoot\third_party\NOTICE.txt", "$PSScriptRoot\third_party\qt\LGPL-3.0.txt" $Licenses -Force
Copy-Item "$PSScriptRoot\third_party\pdfium\licenses\*" "$Licenses\pdfium" -Force
Copy-Item "$PSScriptRoot\third_party\pdfium\LICENSE" "$Licenses\pdfium\pdfium-binaries.txt" -Force
Write-Host "Ready: $Dist\PDFjord.exe"
