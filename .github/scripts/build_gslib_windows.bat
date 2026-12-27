@echo off
REM Set up the MSVC x64 developer environment and the ifx environment, then run
REM gslib_ci.py with all arguments passed through.
REM
REM Environment:
REM   IFX_VERSION   compiler directory name under oneAPI\compiler (default 2025.3)
REM ifx produces MSVC-ABI objects and links with Microsoft link.exe, so vcvars64.bat
REM must come first (docs/plan.md 1.2). vswhere picks the newest Visual Studio with
REM the x64 C++ tools, which is VS 2022 or VS 2026 depending on the runner image.

setlocal
if "%IFX_VERSION%"=="" set "IFX_VERSION=2025.3"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if "%VSINSTALL%"=="" (echo ::error::no Visual Studio with x64 C++ tools found & exit /b 1)
echo Visual Studio: %VSINSTALL%
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 (echo ::error::vcvars64.bat failed & exit /b 1)

set "IFX_VARS=C:\Program Files (x86)\Intel\oneAPI\compiler\%IFX_VERSION%\env\vars.bat"
if not exist "%IFX_VARS%" (echo ::error::"%IFX_VARS%" not found & exit /b 1)
call "%IFX_VARS%" intel64
if errorlevel 1 (echo ::error::ifx vars.bat failed & exit /b 1)

where ifx || (echo ::error::ifx not on PATH after vars.bat & exit /b 1)
where ninja || (echo ::error::ninja not on PATH & exit /b 1)

python "%~dp0gslib_ci.py" %*
exit /b %ERRORLEVEL%
