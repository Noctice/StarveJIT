@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1
title StarveJIT Windows x64 uninstall

set "SJ_ROOT=%~dp0."
set "SJ_GAME=%~1"
set "SJ_MODE=bat-launcher-uninstall"
set "SJ_SETUP=%~dp0install.ps1"
if not exist "%SJ_SETUP%" set "SJ_SETUP=%~dp0..\tools\install.ps1"
if not exist "%SJ_SETUP%" if exist "%~dp0..\..\tools\install.ps1" set "SJ_ROOT=%~dp0..\.."
if not exist "%SJ_SETUP%" set "SJ_SETUP=%~dp0..\..\tools\install.ps1"
if not exist "%SJ_SETUP%" goto :basic
set "SJ_PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%SJ_PS%" set "SJ_PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if exist "%SJ_PS%" goto :run
where pwsh.exe >nul 2>&1 || goto :basic
set "SJ_PS=pwsh.exe"
:run
"%SJ_PS%" -NoProfile -STA -ExecutionPolicy Bypass -Command "[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false); $ErrorActionPreference='Stop'; try { & $env:SJ_SETUP -LocalPackage $env:SJ_ROOT -DstDir $env:SJ_GAME -Uninstall } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }"
if errorlevel 1 goto :fail
goto :ok

:basic
rem No PowerShell or missing helper: support explicit paths, Steam registry and common roots.
set "SJ_MODE=bat-basic-uninstall"
set "DST_DIR="
set "ONLY32_DIR="
set "BIN64_DIR="
set "BEST_CLIENT=0"
set "BEST_BUILD=-1"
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
        for /f "tokens=2,*" %%A in ('reg query %%K /v InstallLocation 2^>nul ^| findstr /i "InstallLocation"') do (
            call :consider_dir "%%B"
        )
    )
    for %%L in (C D E F G H I J K L M N O P Q R S T U V W X Y Z) do (
        if exist "%%L:\" (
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
                if exist "%%~P\steamapps\" call :consider_lib "%%~P"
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
call :log failed dst_not_found
goto :fail

:target
set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"
set "SJ_REPORT_DEST=%BIN64_DIR%\StarveJIT"
echo Target: "%BIN64_DIR%"
if exist "%TARGET_DLL%" (
    call :owned
    if errorlevel 1 (
        echo Keeping unrelated dbghelp.dll and any backup.
    ) else (
        del /f /q "%TARGET_DLL%" >nul 2>&1
        if exist "%TARGET_DLL%" (
            call :log failed dll_delete_failed
            goto :fail
        )
        if exist "%TARGET_DLL%.bak" (
            move /y "%TARGET_DLL%.bak" "%TARGET_DLL%" >nul 2>&1
            if errorlevel 1 (
                call :log failed backup_restore_failed
                goto :fail
            )
        )
    )
)
if exist "%SJ_REPORT_DEST%\reporter.version" (
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_REPORT_DEST%\%%F" del /f /q "%SJ_REPORT_DEST%\%%F" >nul 2>&1
        if exist "%SJ_REPORT_DEST%\%%F" (
            call :log failed reporter_delete_failed_%%F
            goto :fail
        )
    )
    rd "%SJ_REPORT_DEST%" 2>nul
)
call :log ok ""
goto :ok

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

:consider_lib
set "CL_ROOT=%~1"
if not exist "%CL_ROOT%\steamapps\" exit /b 0
set "CL_DIR="
if exist "%CL_ROOT%\steamapps\appmanifest_322330.acf" (
    for /f "usebackq tokens=1,*" %%A in ("%CL_ROOT%\steamapps\appmanifest_322330.acf") do (
        if /i "%%~A"=="installdir" set "CL_DIR=%%~B"
    )
)
if defined CL_DIR call :consider_dir "%CL_ROOT%\steamapps\common\%CL_DIR%"
if exist "%CL_ROOT%\steamapps\common\Don't Starve Together\" call :consider_dir "%CL_ROOT%\steamapps\common\Don't Starve Together"
set "CL_DIR="
if exist "%CL_ROOT%\steamapps\appmanifest_343050.acf" (
    for /f "usebackq tokens=1,*" %%A in ("%CL_ROOT%\steamapps\appmanifest_343050.acf") do (
        if /i "%%~A"=="installdir" set "CL_DIR=%%~B"
    )
)
if defined CL_DIR call :consider_dir "%CL_ROOT%\steamapps\common\%CL_DIR%"
if exist "%CL_ROOT%\steamapps\common\Don't Starve Together Dedicated Server\" call :consider_dir "%CL_ROOT%\steamapps\common\Don't Starve Together Dedicated Server"
exit /b 0

:consider_dir
set "CD_CAND=%~1"
if not defined CD_CAND exit /b 0
set "CD_SAVED_DST=%DST_DIR%"
set "DST_DIR="
set "CAND=%CD_CAND%"
call :normalize
set "CD_NORM=%DST_DIR%"
set "DST_DIR=%CD_SAVED_DST%"
if not defined CD_NORM exit /b 0
set "CD_CLIENT=0"
set "CD_APPID=343050"
if exist "%CD_NORM%\bin64\dontstarve_steam_x64.exe" (
    set "CD_CLIENT=1"
    set "CD_APPID=322330"
)
set "CD_BUILD=0"
for %%N in ("%CD_NORM%") do set "CD_LEAF=%%~nxN"
for %%P in ("%CD_NORM%\..") do (
    set "CD_PARENT=%%~nxP"
    set "CD_STEAMAPPS=%%~dpP"
)
if /i "%CD_PARENT%"=="common" call :read_buildid "%CD_STEAMAPPS%appmanifest_%CD_APPID%.acf"
if not defined DST_DIR goto :accept_cand
if %CD_CLIENT% GTR %BEST_CLIENT% goto :accept_cand
if %CD_CLIENT% LSS %BEST_CLIENT% exit /b 0
if %CD_BUILD% GTR %BEST_BUILD% goto :accept_cand
exit /b 0
:accept_cand
set "DST_DIR=%CD_NORM%"
set "BEST_CLIENT=%CD_CLIENT%"
set "BEST_BUILD=%CD_BUILD%"
exit /b 0

:read_buildid
set "CD_BUILD=0"
set "CD_IDIR="
if not exist "%~1" exit /b 0
for /f "usebackq tokens=1,*" %%A in ("%~1") do (
    if /i "%%~A"=="buildid" set "CD_BUILD=%%~B"
    if /i "%%~A"=="installdir" set "CD_IDIR=%%~B"
)
if defined CD_IDIR if /i not "%CD_IDIR%"=="%CD_LEAF%" set "CD_BUILD=0"
set "CD_BAD="
for /f "delims=0123456789" %%X in ("%CD_BUILD%") do set "CD_BAD=1"
if defined CD_BAD set "CD_BUILD=0"
if not defined CD_BUILD set "CD_BUILD=0"
:strip_zero
if "%CD_BUILD%"=="0" exit /b 0
if not "%CD_BUILD:~0,1%"=="0" exit /b 0
set "CD_BUILD=%CD_BUILD:~1%"
if not defined CD_BUILD set "CD_BUILD=0"
goto :strip_zero

:normalize
if not defined CAND exit /b 0
set "CAND=%CAND:"=%"
set "CAND=%CAND:/=\%"
if not defined CAND exit /b 0
for %%D in ("%CAND%") do set "CAND=%%~fD"
:strip_slash
if not defined CAND exit /b 0
if not "%CAND:~-1%"=="\" goto :strip_done
if "%CAND:~1%"==":\" goto :strip_done
set "CAND=%CAND:~0,-1%"
goto :strip_slash
:strip_done
for %%D in ("%CAND%") do if /i "%%~nxD"=="bin64" for %%P in ("%%~fD\..") do set "CAND=%%~fP"
if exist "%CAND%\bin64\dontstarve_steam_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin64\dontstarve_dedicated_server_nullrenderer_x64.exe" set "DST_DIR=%CAND%"
if exist "%CAND%\bin\dontstarve_steam.exe" set "ONLY32_DIR=%CAND%"
exit /b 0

:log
set "SJ_LOG_DIR=%TEMP%"
if not defined SJ_LOG_DIR set "SJ_LOG_DIR=%TMP%"
if not defined SJ_LOG_DIR exit /b 0
set "SJ_LOG_T=%BIN64_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=%DST_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=%ONLY32_DIR%"
if not defined SJ_LOG_T set "SJ_LOG_T=(none)"
>>"%SJ_LOG_DIR%\starvejit_install.log" echo %DATE% %TIME% mode=%SJ_MODE% target="%SJ_LOG_T%" source="(none)" source_check=n/a result=%~1 reason="%~2" 2>nul
exit /b 0

:fail
echo [ERROR] uninstall failed. Check the folder and close DST before retrying.
if "%~1"=="" pause
exit /b 1
:ok
echo [OK] StarveJIT uninstall complete.
if "%~1"=="" pause
exit /b 0
