@echo off
rem usage: [set VCVARS=<path to vcvars64.bat>] [set GW_VCVER=-vcvars_ver=14.44] [set GW_DELETE_FIRST=1]
rem        repro.bat <workdir> [/INCREMENTAL|/INCREMENTAL:NO]
rem Run it from this folder; it writes only into <workdir>. See README.md.
rem L.lib = a.obj b.obj c.obj ; t.exe = main.obj + L.lib (uses fa, fb; c.obj is never linked in).
rem step 1: full link. step 2: c.obj grows (so a.obj/b.obj move inside the re-archived L.lib, bytes unchanged)
rem         and main.obj gains one string literal -> incremental relink. step 3: the same link once more.
setlocal
if "%1"=="" (echo usage: repro.bat ^<workdir^> [/INCREMENTAL^|/INCREMENTAL:NO] & exit /b 2)
set W=%1
set INC=%2
if "%INC%"=="" set INC=/INCREMENTAL
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not defined VCVARS for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -all -prerelease -products * -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (echo vcvars64.bat not found; set VCVARS & exit /b 90)
call "%VCVARS%" %GW_VCVER% >nul
set CF=/nologo /EHsc /O2 /MD /Z7 /bigobj /std:c++latest /c
if exist %W% rmdir /s /q %W%
mkdir %W%
for /f "tokens=*" %%v in ('link 2^>^&1 ^| findstr /c:"Version"') do echo %%v   [%INC%]
cl %CF% /Fo%W%\a.obj a.cpp >nul || exit /b 91
cl %CF% /Fo%W%\b.obj b.cpp >nul || exit /b 91
cl %CF% /Fo%W%\c.obj c1.cpp >nul || exit /b 91
cl %CF% /Fo%W%\main.obj main1.cpp >nul || exit /b 91
lib /nologo /out:%W%\L.lib %W%\a.obj %W%\b.obj %W%\c.obj || exit /b 92
set LK=link /nologo %W%\main.obj /out:%W%\t.exe /debug %INC% /subsystem:console %W%\L.lib /verbose:incr
%LK%
echo step 1 (first link): exit code %errorlevel%
ping -n 3 127.0.0.1 >nul
cl %CF% /Fo%W%\c.obj c2.cpp >nul || exit /b 91
cl %CF% /Fo%W%\main.obj main2.cpp >nul || exit /b 91
if "%GW_DELETE_FIRST%"=="1" del %W%\L.lib
lib /nologo /out:%W%\L.lib %W%\a.obj %W%\b.obj %W%\c.obj || exit /b 92
%LK%
echo step 2 (relink after the change): exit code %errorlevel%
if exist %W%\t.ilk (echo    t.ilk still exists) else (echo    t.ilk is gone)
%LK%
echo step 3 (same command again): exit code %errorlevel%
