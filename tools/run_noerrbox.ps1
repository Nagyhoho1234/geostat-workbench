<#
.SYNOPSIS
  Runs a command with Windows critical-error dialogs turned off.

.DESCRIPTION
  Calls SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
  SEM_NOOPENFILEERRORBOX) in this process, then runs the command. Child
  processes inherit the error mode, so a program that cannot find a DLL exits
  with 0xC0000135 instead of opening a modal "... was not found" dialog that
  blocks until someone clicks it. Use it for ctest runs, the applications and
  tools/package_smoke.ps1 (which sets the same mode itself).

  The exit code of the command is returned unchanged; loader failures are also
  reported by name on stderr (for example "exit 0xC0000135 (missing DLL)").

.EXAMPLE
  powershell -NoProfile -ExecutionPolicy Bypass -File tools\run_noerrbox.ps1 ctest --test-dir C:\gw\build\x\msvc-local -j 12
#>
param(
    [Parameter(Mandatory = $true, Position = 0)][string]$Command,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Arguments
)

function Set-NoErrorBoxMode {
    if (-not ('GwNoErrBox.Native' -as [type])) {
        Add-Type -Namespace GwNoErrBox -Name Native -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll")]
public static extern uint SetErrorMode(uint uMode);
'@
    }
    # SEM_FAILCRITICALERRORS 0x0001 | SEM_NOGPFAULTERRORBOX 0x0002 | SEM_NOOPENFILEERRORBOX 0x8000
    [void][GwNoErrBox.Native]::SetErrorMode(0x8003)
}

function Get-ExitCodeName([int]$code) {
    # Windows PowerShell parses 0xC0000135 as the Int32 -1073741515, the value
    # the exit code has, so the cases compare Int32 to Int32.
    $u = [int]$code
    switch ($u) {
        0xC0000135 { return 'missing DLL' }
        0xC0000139 { return 'DLL entry point not found' }
        0xC000007B { return 'bad DLL image (wrong architecture?)' }
        0xC0000142 { return 'DLL initialisation failed' }
        0xC0000005 { return 'access violation' }
        0xC0000409 { return 'stack buffer overrun / fail-fast' }
        0xC00000FD { return 'stack overflow' }
        default { return '' }
    }
}

Set-NoErrorBoxMode
if ($Arguments) { & $Command @Arguments } else { & $Command }
$rc = $LASTEXITCODE
if ($null -eq $rc) { $rc = $(if ($?) { 0 } else { 1 }) }
$name = Get-ExitCodeName $rc
if ($name) { [Console]::Error.WriteLine(('run_noerrbox: exit 0x{0:X8} ({1})' -f [int]$rc, $name)) }
exit $rc
