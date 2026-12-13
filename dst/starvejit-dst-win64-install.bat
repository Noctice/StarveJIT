@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1
title StarveJIT Windows x64 install

set "SJ_ROOT=%~dp0."
set "SJ_GAME=%~1"
set "SJ_SETUP=%~dp0install.ps1"
if not exist "%SJ_SETUP%" set "SJ_SETUP=%~dp0..\tools\install.ps1"
if not exist "%SJ_SETUP%" goto :basic
set "SJ_PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%SJ_PS%" set "SJ_PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if exist "%SJ_PS%" goto :run
where pwsh.exe >nul 2>&1 || goto :basic
set "SJ_PS=pwsh.exe"
:run
"%SJ_PS%" -NoProfile -STA -ExecutionPolicy Bypass -Command "[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false); $ErrorActionPreference='Stop'; try { & $env:SJ_SETUP -LocalPackage $env:SJ_ROOT -DstDir $env:SJ_GAME } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }"
if errorlevel 1 goto :fail
goto :ok

:basic
rem No PowerShell or missing helper: support explicit paths, Steam registry and common roots.
set "DST_DIR="
set "ONLY32_DIR="
set "CAND=%SJ_GAME%"
if defined CAND (
    call :normalize
    if not defined DST_DIR goto :missing
)
if not defined DST_DIR (
    for %%R in ("%~dp0..\.." "%~dp0..\..\.." "%~dp0..") do (
        set "CAND=%%~fR"
        if not defined DST_DIR call :normalize
    )
)
if not defined DST_DIR (
    for %%K in (
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    ) do (
        if not defined DST_DIR (
            for /f "tokens=2,*" %%A in ('reg query %%K /v InstallLocation 2^>nul ^| findstr /i "InstallLocation"') do (
                set "CAND=%%B"
                if not defined DST_DIR call :normalize
            )
        )
    )
)

if not defined DST_DIR (
    for %%L in (C D E F G H I J K L M N O P Q R S T U V W X Y Z) do (
        if not defined DST_DIR if exist "%%L:\" (
            for %%P in (
                "%%L:\Program Files (x86)\Steam"
                "%%L:\Program Files\Steam"
                "%%L:\Steam"
                "%%L:\SteamLibrary"
                "%%L:\Games\Steam"
                "%%L:\Games\SteamLibrary"
                "%%L:\Game\Steam"
                "%%L:\Game\SteamLibrary"
            ) do (
                if not defined DST_DIR if exist "%%~P\steamapps\common\Don't Starve Together\bin64\dontstarve_steam_x64.exe" (
                    set "DST_DIR=%%~P\steamapps\common\Don't Starve Together"
                )
            )
        )
    )
)

if defined DST_DIR goto :target
echo Drag your 64-bit DST game folder here and press Enter.
set "CAND="
set /p "CAND=> "
if defined CAND call :normalize
if defined DST_DIR goto :target
:missing
echo [ERROR] Cannot find a 64-bit DST installation. Drag the game folder onto this script.
if defined ONLY32_DIR echo Only the 32-bit edition was found.
goto :fail

:target
set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"
set "SJ_REPORT_DEST=%BIN64_DIR%\StarveJIT"
echo Target: "%BIN64_DIR%"
set "PROXY_DLL=%~dp0dbghelp.dll"
if exist "%~dp0bin64\dbghelp.dll" set "PROXY_DLL=%~dp0bin64\dbghelp.dll"
if not exist "%PROXY_DLL%" set "PROXY_DLL=%~dp0..\lib\win64\dbghelp.dll"
if not exist "%PROXY_DLL%" goto :incomplete
for %%D in ("%PROXY_DLL%") do (
    if %%~zD EQU 0 goto :incomplete
    pushd "%%~dpD" || goto :fail
)
findstr /m /l /c:"[StarveJIT pid=" dbghelp.dll >nul 2>&1 || goto :invalid
findstr /m /i /l /c:"libwinpthread-1.dll" /c:"libgcc_s_seh-1.dll" /c:"libstdc++-6.dll" dbghelp.dll >nul 2>&1 && goto :invalid
popd
for %%D in ("%PROXY_DLL%") do set "SJ_REPORT_SRC=%%~dpDStarveJIT"
if exist "%SJ_REPORT_SRC%\" (
    for %%F in (StarveJITReporter.exe reporter.version dsn.txt) do (
        if not exist "%SJ_REPORT_SRC%\%%F" goto :incomplete
        for %%A in ("%SJ_REPORT_SRC%\%%F") do if %%~zA EQU 0 goto :incomplete
    )
)
if exist "%TARGET_DLL%" (
    call :owned
    if errorlevel 1 (
        if exist "%TARGET_DLL%.bak" goto :conflict
        copy /b /y "%TARGET_DLL%" "%TARGET_DLL%.bak" >nul || goto :fail
    )
)
if exist "%SJ_REPORT_SRC%\" (
    if not exist "%SJ_REPORT_DEST%\" mkdir "%SJ_REPORT_DEST%" || goto :fail
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        copy /b /y "%SJ_REPORT_SRC%\%%F" "%SJ_REPORT_DEST%\%%F" >nul || goto :fail
    )
    echo Reports include logs, Lua locals, telemetry and minidumps. Disable with STARVEJIT_REPORTS=0.
)
copy /b /y "%PROXY_DLL%" "%TARGET_DLL%" >nul || goto :fail
goto :ok

:invalid
popd
echo [ERROR] Use a standalone StarveJIT x64 build. This DLL is invalid or needs a separate runtime.
goto :fail

:incomplete
echo [ERROR] Incomplete package. Extract the entire archive and try again.
goto :fail
:conflict
echo [ERROR] Both a third-party DLL and backup exist. Keeping both.
goto :fail

:owned
rem FINDSTR cannot open some Unicode paths. Pass an ASCII relative filename.
pushd "%BIN64_DIR%" || exit /b 1
findstr /m /l /c:"[StarveJIT pid=" dbghelp.dll >nul 2>&1 || goto :notowned
findstr /m /l /c:"Lua 5.1 C API entrypoints redirected" dbghelp.dll >nul 2>&1 || goto :notowned
popd
exit /b 0
:notowned
popd
exit /b 1

:normalize
if not defined CAND exit /b 0
set "CAND=%CAND:"=%"
for %%D in ("%CAND%") do set "CAND=%%~fD"
for %%D in ("%CAND%") do if /i "%%~nxD"=="bin64" for %%P in ("%%~fD\..") do set "CAND=%%~fP"
if exist "%CAND%\bin64\dontstarve_steam_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin64\dontstarve_dedicated_server_nullrenderer_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin\dontstarve_steam.exe" set "ONLY32_DIR=%CAND%"
exit /b 0

:fail
echo [ERROR] install failed. Check the folder and close DST before retrying.
if "%~1"=="" pause
exit /b 1
:ok
echo [OK] StarveJIT install complete.
if "%~1"=="" pause
exit /b 0
