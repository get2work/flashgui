@echo off
setlocal EnableExtensions DisableDelayedExpansion
if not "%~2"=="" exit /b 2
if "%~1"=="Debug" (set "flags=/Od /MTd /D_DEBUG") else if "%~1"=="Release" (set "flags=/O2 /MT /DNDEBUG") else exit /b 2
if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" exit /b 2
set "CL="
set "_CL_="
set "LINK="
set "_LINK_="
set "VSLANG=1033"
set "NoDefaultCurrentDirectoryInExePath=1"
set "TEMP=%CD%"
set "TMP=%CD%"

rem Always use the checkout verifier, never a script from the prepared directory.
set "scan=%CD%"
:search
for %%i in ("%scan%") do if /i "%%~nxi"=="_scratch" goto found
for %%i in ("%scan%\..") do set "parent=%%~fi"
if /i "%parent%"=="%scan%" exit /b 2
set "scan=%parent%"
goto search
:found
set "check=%scan%\..\tests\resize_behavior\prepare.py"
python -I -B -S "%check%" --verify %~1 || exit /b 2
cl /nologo /std:c++17 /permissive- /utf-8 /EHsc /DNOMINMAX /W3 /WX /bigobj %flags% /Fo%~1.obj /Fe%~1.pending.exe driver.cpp /link /WX /incremental:no || exit /b 2
dumpbin /nologo /dependents %~1.pending.exe > %~1.imports || exit /b 2
type %~1.imports
python -I -B -S "%check%" --imports %~1 || exit /b 2
ren %~1.pending.exe %~1.exe || exit /b 2
exit /b 0
