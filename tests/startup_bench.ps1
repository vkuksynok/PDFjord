# Measures the time from process creation until the first page is on screen.
#   .\tests\startup_bench.ps1 -Pdf some.pdf [-Runs 10] [-Exe path] [-Cold]
# -Cold runs a fresh copy of the program every time and drops it and the PDF
#  from the Windows file cache first, which is close to the first start after
#  switching the computer on. (Files that already ran stay cached, so the
#  original folder cannot be used for this.)
param(
    [Parameter(Mandatory)][string]$Pdf,
    [int]$Runs = 10,
    [string]$Exe,
    [switch]$Cold
)
# Not in param(): Windows PowerShell started with -File does not know its folder there yet.
if (-not $Exe) { $Exe = "$PSScriptRoot\..\dist\PDFjord.exe" }
$Exe = (Resolve-Path $Exe).Path
$Pdf = (Resolve-Path $Pdf).Path
$trace = Join-Path $env:TEMP "pdfjord_trace_$PID.txt"
$env:PDFJORD_TRACE = $trace
$env:PDFJORD_BENCH = "1"
$env:PDFJORD_SETTINGS = Join-Path $env:TEMP "pdfjord_bench_$PID.ini"

if ($Cold) {
    Add-Type -Namespace Bench -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr p, uint d, uint f, IntPtr t);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
'@
}
$original = $Exe
$copies = Join-Path $env:TEMP "pdfjord_cold_$PID"

$all = @{}
$order = @()
for ($i = 0; $i -lt $Runs; $i++) {
    if ($Cold) {
        $folder = Join-Path $copies $i
        Copy-Item (Split-Path $original) $folder -Recurse
        $Exe = Join-Path $folder (Split-Path $original -Leaf)
        Start-Sleep -Milliseconds 400 # let the copy reach the disk
        # Opening a file unbuffered makes Windows discard its cached pages.
        $files = @(Get-ChildItem $folder -Recurse -File | ForEach-Object FullName) + $Pdf
        foreach ($f in $files) {
            $h = [Bench.Native]::CreateFileW($f, 2147483648, 7, [IntPtr]::Zero, 3, 0x20000000, [IntPtr]::Zero)
            if ($h.ToInt64() -ne -1) { [void][Bench.Native]::CloseHandle($h) }
        }
    }
    Remove-Item $trace -ErrorAction SilentlyContinue
    $p = Start-Process $Exe -ArgumentList "`"$Pdf`"" -PassThru
    if (-not $p.WaitForExit(8000)) { $p.Kill(); Write-Host "run ${i}: no page after 8 s, giving up"; break }
    foreach ($line in Get-Content $trace -ErrorAction SilentlyContinue) {
        $name, $ms = $line -split '='
        if (-not $all.ContainsKey($name)) { $all[$name] = @(); $order += $name }
        $all[$name] += [double]$ms
    }
}
Remove-Item $trace -ErrorAction SilentlyContinue
if ($Cold) { Start-Sleep -Milliseconds 300; Remove-Item $copies -Recurse -Force -ErrorAction SilentlyContinue }
$env:PDFJORD_TRACE = $null
$env:PDFJORD_BENCH = $null
Remove-Item $env:PDFJORD_SETTINGS -ErrorAction SilentlyContinue
$env:PDFJORD_SETTINGS = $null
foreach ($name in $order) {
    $v = @($all[$name] | Sort-Object)
    "{0,-16} median {1,6:N0} ms   best {2,6:N0}   worst {3,6:N0}   ({4} runs)" -f $name, $v[[int][math]::Floor($v.Count / 2)], $v[0], $v[-1], $v.Count
}
