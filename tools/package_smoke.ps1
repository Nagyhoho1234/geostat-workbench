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
    4. gwb self-test                     exit 0, "gwb self-test: OK", bundled GSLIB found
    5. GeostatWorkbench.exe --self-test  QT_QPA_PLATFORM=offscreen, on a copy of the
                                         sample project: exit code exactly 0 and
                                         "GeostatWorkbench self-test: OK"; every DLL it
                                         loaded (GW_SELF_TEST_MODULES list) comes from
                                         the package or C:\Windows
    6. licences                          licenses/Qt/LGPL-3.0-only.txt, GPL-3.0-only.txt,
                                         THIRD-PARTY-ATTRIBUTIONS.txt (for the shipped Qt
                                         version), licenses/CGAL/GPL-3.0-or-later.txt;
                                         THIRD-PARTY-NOTICES.txt names the GPL parts and
                                         has no "OPEN ITEM"

  Exit code = number of failed checks.

.PARAMETER Zip
  The package. Default: the newest GeostatWorkbench-*.zip in -BuildDir.
.PARAMETER BuildDir
  Build directory searched for the ZIP (default %GW_BUILD_ROOT%\msvc-local, else build\msvc-local).
.PARAMETER GuiSeconds
  Time limit for GeostatWorkbench --self-test (default 120).
.PARAMETER Keep
  Keep the temporary directory.
#>
[CmdletBinding()]
param(
    [string]$Zip,
    [string]$BuildDir = $(if ($env:GW_BUILD_ROOT) { Join-Path $env:GW_BUILD_ROOT 'msvc-local' } else { 'build\msvc-local' }),
    [int]$GuiSeconds = 120,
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

# No modal loader/crash dialogs: a missing DLL must end the program with
# 0xC0000135 instead of blocking the run. Child processes inherit the mode.
if (-not ('GwSmoke.Native' -as [type])) {
    Add-Type -Namespace GwSmoke -Name Native -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll")]
public static extern uint SetErrorMode(uint uMode);
'@
}
[void][GwSmoke.Native]::SetErrorMode(0x8003)   # SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX

function Format-ExitCode([int]$code) {
    # Windows PowerShell parses 0xC0000135 as the Int32 -1073741515, the value
    # the exit code has, so the cases compare Int32 to Int32.
    $u = [int]$code
    $name = switch ($u) {
        0xC0000135 { 'missing DLL' }
        0xC0000139 { 'DLL entry point not found' }
        0xC000007B { 'bad DLL image' }
        0xC0000142 { 'DLL initialisation failed' }
        0xC0000005 { 'access violation' }
        0xC0000409 { 'fail-fast' }
        default { '' }
    }
    if ($name) { return ('0x{0:X8} ({1})' -f $u, $name) }
    return [string]$code
}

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
    if (-not $p.WaitForExit($timeoutSec * 1000)) { $p.Kill(); $p.WaitForExit(); return @{ Code = -1; CodeText = 'timeout'; Out = $out.Result; Err = 'timeout' } }
    $p.WaitForExit()
    return @{ Code = $p.ExitCode; CodeText = (Format-ExitCode $p.ExitCode); Out = $out.Result; Err = $err.Result }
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
Add-Result 'gwb services' ($r.Code -eq 0 -and $lines.Count -gt 0) ("exit {0}, {1} services{2}" -f $r.CodeText, $lines.Count, $(if ($r.Err) { '; stderr: ' + $r.Err.Trim() } else { '' }))

# ---- 2. gwb gslib list ----------------------------------------------------------------------
$r = Invoke-Packaged $gwb @('gslib', 'list') 60
$progs = @($r.Out -split "`r?`n" | Where-Object { $_.Trim() })
$errs = @($progs | Where-Object { $_ -match '\(error:' })
Add-Result 'gwb gslib list' ($r.Code -eq 0 -and $progs.Count -ge 48 -and $errs.Count -eq 0) ("exit {0}, {1} programs, {2} schema errors" -f $r.CodeText, $progs.Count, $errs.Count)

# ---- 3. gwb gslib run kt3d on the sample project --------------------------------------------
$proj = Join-Path $work 'cluster-kt3d.gwproj'
Copy-Item -Recurse (Join-Path $pkg 'samples\cluster-kt3d.gwproj') $proj
$r = Invoke-Packaged $gwb @('gslib', 'run', 'kt3d', '--project', $proj, '--quiet') 300
$runs = @(Get-ChildItem (Join-Path $proj 'runs') -Directory -ErrorAction SilentlyContinue)
$grids = @(Get-ChildItem (Join-Path $proj 'grids') -Filter '*.gwgrid' -ErrorAction SilentlyContinue)
$kt3dOut = @($runs | ForEach-Object { Join-Path $_.FullName 'kt3d.out' } | Where-Object { Test-Path $_ })
$okRun = $r.Code -eq 0 -and $runs.Count -eq 1 -and $grids.Count -eq 1 -and $kt3dOut.Count -eq 1
$detail = "exit {0}, {1} run(s), {2} grid(s), kt3d.out {3}" -f $r.CodeText, $runs.Count, $grids.Count, $(if ($kt3dOut.Count) { 'present' } else { 'missing' })
if (-not $okRun) { $detail += "; stdout: " + $r.Out.Trim() + "; stderr: " + $r.Err.Trim() }
Add-Result 'gwb gslib run kt3d' $okRun $detail

# ---- 4. gwb self-test ----------------------------------------------------------------------
$r = Invoke-Packaged $gwb @('self-test') 60
$okSt = $r.Code -eq 0 -and $r.Out -match '^gwb self-test: OK \(' -and $r.Out -match 'GSLIB 49 programs'
Add-Result 'gwb self-test' $okSt ("exit {0}: {1}{2}" -f $r.CodeText, $r.Out.Trim(), $(if ($r.Err) { '; stderr: ' + $r.Err.Trim() } else { '' }))

# ---- 5. GUI --self-test, offscreen ------------------------------------------------------------
$guiProj = Join-Path $work 'gui-selftest.gwproj'
Copy-Item -Recurse (Join-Path $pkg 'samples\cluster-kt3d.gwproj') $guiProj
$modList = Join-Path $work 'gui-modules.txt'
$r = Invoke-Packaged $gui @('--self-test', $guiProj) $GuiSeconds @{ QT_QPA_PLATFORM = 'offscreen'; GW_SELF_TEST_MODULES = $modList }
$line = ($r.Out -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -First 1)
if (-not $line) { $line = '(no output)' }
$foreign = @()
$nmod = 0
if (Test-Path $modList) {
    $mods = @(Get-Content $modList | Where-Object { $_.Trim() })
    $nmod = $mods.Count
    $foreign = @($mods | Where-Object {
            -not $_.StartsWith($pkg, [StringComparison]::OrdinalIgnoreCase) -and
            -not $_.StartsWith($sysroot, [StringComparison]::OrdinalIgnoreCase) })
} else {
    $foreign = @('(no module list written)')
}
$okGui = $r.Code -eq 0 -and $line -match '^GeostatWorkbench self-test: OK \(' -and $foreign.Count -eq 0 -and $nmod -gt 0
$detail = "exit {0}: {1}; {2} DLLs loaded, outside package/Windows: {3}" -f $r.CodeText, $line.Trim(), $nmod, $foreign.Count
if ($foreign.Count) { $detail += ' (' + ($foreign -join ', ') + ')' }
if ($r.Err) { $detail += '; stderr: ' + $r.Err.Trim() }
Add-Result 'GUI --self-test' $okGui $detail

# ---- 6. licences ------------------------------------------------------------------------------
$lic = Join-Path $pkg 'licenses'
$need = @('Qt\LGPL-3.0-only.txt', 'Qt\GPL-3.0-only.txt', 'Qt\THIRD-PARTY-ATTRIBUTIONS.txt', 'CGAL\GPL-3.0-or-later.txt', 'GSLIB\NOTICE.txt', 'LICENSE.txt')
$missing = @($need | Where-Object { -not (Test-Path (Join-Path $lic $_)) })
$problems = New-Object System.Collections.Generic.List[string]
foreach ($m in $missing) { $problems.Add("missing licenses\$m") }
if (($missing -notcontains 'Qt\LGPL-3.0-only.txt') -and -not (Select-String -Quiet -Path (Join-Path $lic 'Qt\LGPL-3.0-only.txt') -Pattern 'GNU LESSER GENERAL PUBLIC LICENSE')) { $problems.Add('LGPL-3.0 text wrong') }
if (($missing -notcontains 'Qt\GPL-3.0-only.txt') -and -not (Select-String -Quiet -Path (Join-Path $lic 'Qt\GPL-3.0-only.txt') -Pattern 'GNU GENERAL PUBLIC LICENSE')) { $problems.Add('GPL-3.0 text wrong') }
$qtVer = ''
$qtCore = Join-Path $bin 'Qt6Core.dll'
if (Test-Path $qtCore) { $vi = (Get-Item $qtCore).VersionInfo; $qtVer = '{0}.{1}.{2}' -f $vi.FileMajorPart, $vi.FileMinorPart, $vi.FileBuildPart }
if (($missing -notcontains 'Qt\THIRD-PARTY-ATTRIBUTIONS.txt')) {
    $first = Get-Content (Join-Path $lic 'Qt\THIRD-PARTY-ATTRIBUTIONS.txt') -TotalCount 1
    if ($qtVer -and $first -ne "Qt version: $qtVer") { $problems.Add("attributions are for '$first', Qt6Core.dll is $qtVer") }
}
$notices = Join-Path $pkg 'THIRD-PARTY-NOTICES.txt'
$ntext = if (Test-Path $notices) { Get-Content -Raw $notices } else { '' }
if ($ntext -match 'OPEN ITEM') { $problems.Add('THIRD-PARTY-NOTICES.txt contains "OPEN ITEM"') }
foreach ($p in 'Qt Charts', 'GPL-3.0-only', 'CGAL', 'GPL-3.0-or-later', 'LGPL-3.0-only') {
    if ($ntext -notmatch [regex]::Escape($p)) { $problems.Add("THIRD-PARTY-NOTICES.txt does not mention $p") }
}
$nQtTexts = @(Get-ChildItem (Join-Path $lic 'Qt') -Filter '*.txt' -ErrorAction SilentlyContinue).Count
Add-Result 'licences' ($problems.Count -eq 0) $(if ($problems.Count) { $problems -join '; ' } else { "LGPL-3.0, GPL-3.0, Qt $qtVer attributions, $nQtTexts files in licenses\Qt, CGAL GPL text; notices without OPEN ITEM" })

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
