@echo off
REM Install the Intel Fortran compiler (ifx) silently on a Windows CI runner.
REM
REM Adapted from oneapi-src/oneapi-ci scripts/install_windows.bat
REM (SPDX-FileCopyrightText: 2022 Intel Corporation, SPDX-License-Identifier: MIT).
REM Changes: fixed component list handling, explicit failure on download errors,
REM extraction into %RUNNER_TEMP%.
REM
REM Usage: install_ifx_windows.bat <offline-installer-url> <components>
REM   components e.g. intel.oneapi.win.ifort-compiler (ifort-compiler contains ifx)
REM Visual Studio integration is switched off (NEED_VS20xx_INTEGRATION=0), so no
REM Visual Studio installation on the runner is modified.

setlocal
set "URL=%~1"
set "COMPONENTS=%~2"
if "%URL%"=="" (echo usage: %~nx0 URL COMPONENTS & exit /b 2)
if "%COMPONENTS%"=="" (echo usage: %~nx0 URL COMPONENTS & exit /b 2)

set "WORK=%RUNNER_TEMP%"
if "%WORK%"=="" set "WORK=%TEMP%"

echo Downloading %URL%
curl.exe --fail --location --output "%WORK%\oneapi_installer.exe" --url "%URL%" --retry 5 --retry-delay 5
if errorlevel 1 (echo ::error::ifx installer download failed & exit /b 1)

echo Extracting installer
start /b /wait "" "%WORK%\oneapi_installer.exe" -s -x -f "%WORK%\oneapi_extracted" --log extract.log
if errorlevel 1 (echo ::error::ifx installer extraction failed & exit /b 1)
del "%WORK%\oneapi_installer.exe"

echo Installing components: %COMPONENTS%
"%WORK%\oneapi_extracted\bootstrapper.exe" -s --action install --components=%COMPONENTS% --eula=accept -p=NEED_VS2017_INTEGRATION=0 -p=NEED_VS2019_INTEGRATION=0 -p=NEED_VS2022_INTEGRATION=0 --log-dir=.
set installer_exit_code=%ERRORLEVEL%
rd /s /q "%WORK%\oneapi_extracted"
if not "%installer_exit_code%"=="0" echo ::error::ifx bootstrapper exited with %installer_exit_code%
exit /b %installer_exit_code%
