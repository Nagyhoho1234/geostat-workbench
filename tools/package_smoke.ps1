<#
.SYNOPSIS
  Smoke test of the Geostatistics Workbench ZIP package on a clean PATH.

.DESCRIPTION
  Unpacks the ZIP into a temporary directory and runs the packaged programs
  with a minimal environment: PATH holds only the Windows system directories
  (no Qt, vcpkg, Intel or build directories), GW_*/QT_*/PROJ_*/GDAL_* are not
  set, and LOCALAPPDATA/APPDATA/USERPROFILE point into the temporary directory
  so no user configuration (for example a custom GSLIB directory) is read.

  Checks:
    1. gwb services                      exit 0, lists services
    2. gwb gslib list                    exit 0, >= 48 programs, no schema errors
    3. gwb gslib run kt3d                on a copy of samples/cluster-kt3d.gwproj,
                                         with the bundled bin/gslib (no --gslib-bin):
                                         exit 0, a run record and a grid are added
    4. GeostatWorkbench.exe              apps/workbench has no --self-test flag, so it
                                         is started with QT_QPA_PLATFORM=offscreen; it
                                         must still be running after -GuiSeconds, its
                                         loaded DLLs must come from the package or
                                         C:\Windows; then it is killed.

  Exit code = number of failed checks.

.PARAMETER Zip
  The package. Default: the newest GeostatWorkbench-*.zip in -BuildDir.
.PARAMETER BuildDir
  Build directory searched for the ZIP (default C:\gw\build\wsp\msvc-local).
.PARAMETER GuiSeconds
  How long the GUI must stay up (default 10).
.PARAMETER Keep
  Keep the temporary directory.
#>
[CmdletBinding()]
param(
    [string]$Zip,
    [string]$BuildDir = 'C:\gw\build\wsp\msvc-local',
    [int]$GuiSeconds = 10,
    [switch]$Keep
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2

if (-not $Zip) {
    $cand = Get-ChildItem -Path $BuildDir -Filter 'GeostatWorkbench-*.zip' -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $cand) { throw "no GeostatWorkbench-*.zip in $BuildDir (run: cmake --build <build> --target package)" }
    $Zip = $cand.FullName
}
$Zip = (Resolve-Path $Zip).Path

$root = Join-Path ([IO.Path]::GetTempPath()) ('gwsmoke-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$unpack = Join-Path $root 'pkg'
$home_ = Join-Path $root 'home'
$work = Join-Path $root 'work'
New-Item -ItemType Directory -Force -Path $unpack, $home_, $work, (Join-Path $home_ 'AppData\Local'), (Join-Path $home_ 'AppData\Roaming') | Out-Null

Write-Host "package : $Zip ($([math]::Round((Get-Item $Zip).Length / 1MB, 1)) MB)"
Write-Host "temp    : $root"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($Zip, $unpack)
$top = Get-ChildItem -Path $unpack -Directory | Select-Object -First 1
$pkg = if ($top -and (Test-Path (Join-Path $top.FullName 'bin'))) { $top.FullName } else { $unpack }
$bin = Join-Path $pkg 'bin'
$gwb = Join-Path $bin 'gwb.exe'
$gui = Join-Path $bin 'GeostatWorkbench.exe'

# ---- clean environment ---------------------------------------------------------------
$sysroot = $env:SystemRoot
$cleanPath = "$sysroot\System32;$sysroot;$sysroot\System32\Wbem;$sysroot\System32\WindowsPowerShell\v1.0"
$baseEnv = [ordered]@{
    SystemRoot = $sysroot; windir = $sysroot; SystemDrive = $env:SystemDrive
    ComSpec = "$sysroot\System32\cmd.exe"; PATHEXT = '.COM;.EXE;.BAT;.CMD'
    PATH = $cleanPath; TEMP = $work; TMP = $work
    USERPROFILE = $home_; HOMEDRIVE = $env:SystemDrive; HOMEPATH = '\'
    LOCALAPPDATA = (Join-Path $home_ 'AppData\Local'); APPDATA = (Join-Path $home_ 'AppData\Roaming')
    USERNAME = $env:USERNAME; COMPUTERNAME = $env:COMPUTERNAME; OS = $env:OS
    NUMBER_OF_PROCESSORS = $env:NUMBER_OF_PROCESSORS; PROCESSOR_ARCHITECTURE = $env:PROCESSOR_ARCHITECTURE
}
foreach ($bad in 'Qt', 'vcpkg', 'oneAPI', 'Intel', 'gw\build', 'gslib') {
    if ($cleanPath -match [regex]::Escape($bad)) { throw "clean PATH contains '$bad'" }
}

function New-StartInfo([string]$exe, [string[]]$argList, [hashtable]$extra) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($argList | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $psi.WorkingDirectory = $work
    $psi.EnvironmentVariables.Clear()
    foreach ($k in $baseEnv.Keys) { if ($baseEnv[$k]) { $psi.EnvironmentVariables[$k] = [string]$baseEnv[$k] } }
    if ($extra) { foreach ($k in $extra.Keys) { $psi.EnvironmentVariables[$k] = [string]$extra[$k] } }
    return $psi
}

function Invoke-Packaged([string]$exe, [string[]]$argList, [int]$timeoutSec = 300, [hashtable]$extra = $null) {
    $p = [System.Diagnostics.Process]::Start((New-StartInfo $exe $argList $extra))
    $out = $p.StandardOutput.ReadToEndAsync()
    $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($timeoutSec * 1000)) { $p.Kill(); $p.WaitForExit(); return @{ Code = -1; Out = $out.Result; Err = 'timeout' } }
    $p.WaitForExit()
    return @{ Code = $p.ExitCode; Out = $out.Result; Err = $err.Result }
}

$results = New-Object System.Collections.Generic.List[object]
function Add-Result([string]$name, [bool]$ok, [string]$detail) {
    $results.Add([pscustomobject]@{ Check = $name; Result = $(if ($ok) { 'PASS' } else { 'FAIL' }); Detail = $detail })
    $c = if ($ok) { 'Green' } else { 'Red' }
    Write-Host ("[{0}] {1}: {2}" -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $name, $detail) -ForegroundColor $c
}

# ---- 0. layout ------------------------------------------------------------------------------
$gx = @(Get-ChildItem (Join-Path $bin 'gslib') -Filter '*.exe' -ErrorAction SilentlyContinue)
$okLayout = (Test-Path $gwb) -and (Test-Path $gui) -and (Test-Path (Join-Path $bin 'schemas\gslib')) -and
    (Test-Path (Join-Path $pkg 'THIRD-PARTY-NOTICES.txt')) -and (Test-Path (Join-Path $pkg 'samples\cluster-kt3d.gwproj\project.json'))
Add-Result 'layout' ($okLayout -and $gx.Count -eq 49) ("gwb, GUI, schemas, notices, sample project; {0} GSLIB executables" -f $gx.Count)

# ---- 1. gwb services ------------------------------------------------------------------------
$r = Invoke-Packaged $gwb @('services') 60
$lines = @($r.Out -split "`r?`n" | Where-Object { $_ -match '^\s+[\* ]\s+\S' })
Add-Result 'gwb services' ($r.Code -eq 0 -and $lines.Count -gt 0) ("exit {0}, {1} services{2}" -f $r.Code, $lines.Count, $(if ($r.Err) { '; stderr: ' + $r.Err.Trim() } else { '' }))

# ---- 2. gwb gslib list ----------------------------------------------------------------------
$r = Invoke-Packaged $gwb @('gslib', 'list') 60
$progs = @($r.Out -split "`r?`n" | Where-Object { $_.Trim() })
$errs = @($progs | Where-Object { $_ -match '\(error:' })
Add-Result 'gwb gslib list' ($r.Code -eq 0 -and $progs.Count -ge 48 -and $errs.Count -eq 0) ("exit {0}, {1} programs, {2} schema errors" -f $r.Code, $progs.Count, $errs.Count)

# ---- 3. gwb gslib run kt3d on the sample project --------------------------------------------
$proj = Join-Path $work 'cluster-kt3d.gwproj'
Copy-Item -Recurse (Join-Path $pkg 'samples\cluster-kt3d.gwproj') $proj
$r = Invoke-Packaged $gwb @('gslib', 'run', 'kt3d', '--project', $proj, '--quiet') 300
$runs = @(Get-ChildItem (Join-Path $proj 'runs') -Directory -ErrorAction SilentlyContinue)
$grids = @(Get-ChildItem (Join-Path $proj 'grids') -Filter '*.gwgrid' -ErrorAction SilentlyContinue)
$kt3dOut = @($runs | ForEach-Object { Join-Path $_.FullName 'kt3d.out' } | Where-Object { Test-Path $_ })
$okRun = $r.Code -eq 0 -and $runs.Count -eq 1 -and $grids.Count -eq 1 -and $kt3dOut.Count -eq 1
$detail = "exit {0}, {1} run(s), {2} grid(s), kt3d.out {3}" -f $r.Code, $runs.Count, $grids.Count, $(if ($kt3dOut.Count) { 'present' } else { 'missing' })
if (-not $okRun) { $detail += "; stdout: " + $r.Out.Trim() + "; stderr: " + $r.Err.Trim() }
Add-Result 'gwb gslib run kt3d' $okRun $detail

# ---- 4. GUI, offscreen -------------------------------------------------------------------
$psi = New-StartInfo $gui @() @{ QT_QPA_PLATFORM = 'offscreen' }
$p = [System.Diagnostics.Process]::Start($psi)
$gerr = $p.StandardError.ReadToEndAsync()
$gout = $p.StandardOutput.ReadToEndAsync()
$alive = -not $p.WaitForExit($GuiSeconds * 1000)
$foreign = @()
if ($alive) {
    try {
        $p.Refresh()
        $foreign = @($p.Modules | ForEach-Object { $_.FileName } | Where-Object {
                -not $_.StartsWith($pkg, [StringComparison]::OrdinalIgnoreCase) -and
                -not $_.StartsWith($sysroot, [StringComparison]::OrdinalIgnoreCase) })
    } catch { $foreign = @("(module list unavailable: $($_.Exception.Message))") }
    $p.Kill()
    $p.WaitForExit()
    $okGui = $foreign.Count -eq 0
    $detail = "no --self-test flag: started offscreen, alive after $GuiSeconds s, killed; DLLs outside package/Windows: $($foreign.Count)"
    if ($foreign.Count) { $detail += ' (' + ($foreign -join ', ') + ')' }
} else {
    $okGui = $false
    $detail = "exited early with code $($p.ExitCode); stderr: " + $gerr.Result.Trim()
}
Add-Result 'GUI offscreen start' $okGui $detail

# ---- summary --------------------------------------------------------------------------------
$failed = @($results | Where-Object { $_.Result -eq 'FAIL' }).Count
Write-Host ''
$results | Format-Table -AutoSize | Out-String -Width 200 | Write-Host
if ($Keep) {
    Write-Host "kept: $root"
} else {
    Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue
}
exit $failed
