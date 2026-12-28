# Builds PDFjord from nothing and packs it for the Microsoft Store:  .\store\build_msix.ps1
# Partner Center shows the three values under Product identity. Put them into store\package\identity.json:
#   { "Name": "...", "Publisher": "CN=...", "PublisherName": "..." }
# Without that file the package gets a test identity, which the Store does not accept.
# The Store signs the package itself.
param(
    [string]$Qt = "C:\Qt\6.12.0\msvc2022_64",
    [string]$Out = "$PSScriptRoot\..\dist-store"
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path "$PSScriptRoot\..").Path
$work = "$root\build\msix"
$files = "$work\files"       # what goes into the package
$texts = "$work\resources"   # what the resource index is made from

function Invoke-Tool([string]$Exe) {
    $said = & $Exe @args 2>&1 | Out-String
    if ($LASTEXITCODE) { throw "$(Split-Path -Leaf $Exe) failed:`n$said" }
}

$sdk = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1 -ExpandProperty DirectoryName
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$runtime = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory |
    Sort-Object { [version]$_.Parent.Parent.Name } | Select-Object -Last 1 -ExpandProperty FullName
if (-not $sdk -or -not $runtime) { throw "The Windows SDK or the Visual C++ runtime is missing" }

$identity = [pscustomobject]@{ Name = "PDFjord.Test"; Publisher = "CN=PDFjord Test"; PublisherName = "PDFjord Test" }
$test = -not (Test-Path "$PSScriptRoot\package\identity.json")
if (-not $test) { $identity = Get-Content "$PSScriptRoot\package\identity.json" -Raw -Encoding UTF8 | ConvertFrom-Json }
if ((Get-Content "$root\CMakeLists.txt" -Raw) -notmatch 'project\(PDFjord VERSION (\d+\.\d+\.\d+)') { throw "no version" }
$version = "$($Matches[1]).0"   # the Store keeps the last number for itself

if (Test-Path $work) { Remove-Item $work -Recurse -Force }
& "$root\build.ps1" -Qt $Qt -BuildDir "$work\build" -Dist $files

# A PC may be without the Visual C++ runtime, or have one that is too old.
foreach ($dll in "msvcp140", "msvcp140_1", "msvcp140_2", "vcruntime140", "vcruntime140_1") {
    Copy-Item "$runtime\$dll.dll" $files
}

$manifest = Get-Content "$PSScriptRoot\package\AppxManifest.xml" -Raw -Encoding UTF8
foreach ($word in @{ NAME = $identity.Name; PUBLISHER = $identity.Publisher; PUBLISHERNAME = $identity.PublisherName; VERSION = $version }.GetEnumerator()) {
    if (-not $word.Value) { throw "$($word.Key) is missing in identity.json" }
    $manifest = $manifest.Replace("{$($word.Key)}", [Security.SecurityElement]::Escape($word.Value))
}
New-Item -ItemType Directory -Force $texts, $Out | Out-Null
[IO.File]::WriteAllText("$texts\AppxManifest.xml", $manifest)
Copy-Item "$PSScriptRoot\package\Assets", "$PSScriptRoot\package\Strings" $texts -Recurse
Copy-Item "$texts\AppxManifest.xml" $files
Copy-Item "$PSScriptRoot\package\Assets" $files -Recurse

# One index for all languages and sizes: without <packaging> it is not split into several files.
Invoke-Tool "$sdk\makepri.exe" createconfig /cf "$work\priconfig.xml" /dq en-US /o
$config = [xml](Get-Content "$work\priconfig.xml" -Raw)
$packaging = $config.SelectSingleNode("//packaging")
if ($packaging) { [void]$packaging.ParentNode.RemoveChild($packaging) }
$config.Save("$work\priconfig.xml")
Invoke-Tool "$sdk\makepri.exe" new /pr $texts /cf "$work\priconfig.xml" /mn "$texts\AppxManifest.xml" /of "$files\resources.pri" /o

$package = Join-Path (Resolve-Path $Out).Path "PDFjord_$($version)_x64$(if ($test) { '_TEST' }).msix"
Invoke-Tool "$sdk\makeappx.exe" pack /d $files /p $package /o
if ($test) { Write-Warning "Test identity: this package is not for the Store. See the top of build_msix.ps1." }
Write-Host "Package: $package"
