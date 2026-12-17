@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1
title StarveJIT Windows x64 install

set "SJ_ROOT=%~dp0."
set "SJ_GAME=%~1"
set "SJ_MODE=bat-launcher"
set "SJ_SRC_CHECK=not_checked"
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
"%SJ_PS%" -NoProfile -STA -ExecutionPolicy Bypass -Command "[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false); $ErrorActionPreference='Stop'; try { & $env:SJ_SETUP -LocalPackage $env:SJ_ROOT -DstDir $env:SJ_GAME } catch { Write-Host $_.Exception.Message -ForegroundColor Red; exit 1 }"
if errorlevel 1 (
    if not exist "%TEMP%\starvejit_install.log" call :log failed ps_launcher_failed
    goto :fail
)
goto :ok

:basic
rem No PowerShell or missing helper: support explicit paths, Steam registry and common roots.
set "SJ_MODE=bat-basic-install"
set "DST_DIR="
set "ONLY32_DIR="
set "BIN64_DIR="
set "PROXY_DLL="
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
if defined ONLY32_DIR (
    call :log failed only_32bit_dst
) else (
    call :log failed dst_not_found
)
goto :fail

:target
set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"
set "SJ_REPORT_DEST=%BIN64_DIR%\StarveJIT"
set "SJ_SRC_CHECK=missing_dll"
echo Target: "%BIN64_DIR%"
set "PROXY_DLL=%~dp0dbghelp.dll"
if exist "%~dp0bin64\dbghelp.dll" set "PROXY_DLL=%~dp0bin64\dbghelp.dll"
if not exist "%PROXY_DLL%" set "PROXY_DLL=%~dp0..\lib\win64\dbghelp.dll"
if not exist "%PROXY_DLL%" set "PROXY_DLL=%~dp0..\..\lib\win64\dbghelp.dll"
if not exist "%PROXY_DLL%" goto :incomplete
for %%D in ("%PROXY_DLL%") do (
    if %%~zD EQU 0 (
        set "SJ_SRC_CHECK=empty_dll"
        goto :incomplete
    )
    pushd "%%~dpD" || (
        call :log failed source_dir_inaccessible
        goto :fail
    )
)
findstr /m /l /c:"[StarveJIT pid=" dbghelp.dll >nul 2>&1 || (
    set "SJ_SRC_CHECK=invalid_proxy"
    goto :invalid
)
findstr /m /l /c:"Lua 5.1 C API entrypoints redirected" dbghelp.dll >nul 2>&1 || (
    set "SJ_SRC_CHECK=invalid_proxy"
    goto :invalid
)
findstr /m /i /l /c:"libwinpthread-1.dll" /c:"libgcc_s_seh-1.dll" /c:"libstdc++-6.dll" /c:"libssp-0.dll" /c:"libgomp-1.dll" dbghelp.dll >nul 2>&1 && (
    set "SJ_SRC_CHECK=mingw_runtime"
    goto :invalid
)
popd
for %%D in ("%PROXY_DLL%") do set "SJ_REPORT_SRC=%%~dpDStarveJIT"
if exist "%SJ_REPORT_SRC%\" (
    for %%F in (StarveJITReporter.exe reporter.version dsn.txt) do (
        if not exist "%SJ_REPORT_SRC%\%%F" (
            set "SJ_SRC_CHECK=missing_reporter_%%F"
            goto :incomplete
        )
        for %%A in ("%SJ_REPORT_SRC%\%%F") do if %%~zA EQU 0 (
            set "SJ_SRC_CHECK=empty_reporter_%%F"
            goto :incomplete
        )
    )
)
set "SJ_SRC_CHECK=ok"

set "NEED_BAK="
if exist "%TARGET_DLL%" (
    call :owned
    if errorlevel 1 (
        if exist "%TARGET_DLL%.bak" goto :conflict
        set "NEED_BAK=1"
    )
)
set "HAD_REPORTER="
if exist "%SJ_REPORT_DEST%\reporter.version" set "HAD_REPORTER=1"
if exist "%SJ_REPORT_SRC%\" if not defined HAD_REPORTER (
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_REPORT_DEST%\%%F" (
            echo [ERROR] Keeping unrelated file: "%SJ_REPORT_DEST%\%%F"
            call :log failed unrelated_reporter_file
            goto :fail
        )
    )
)

set "CREATED_BAK="
set "CREATED_REPORT_DIR="
set "COPIED_REPORT="
set "SJ_RB_DIR="
set "SJ_REASON="

if defined NEED_BAK (
    copy /b /y "%TARGET_DLL%" "%TARGET_DLL%.bak" >nul 2>&1
    if errorlevel 1 (
        set "SJ_REASON=backup_copy_failed"
        goto :rollback
    )
    set "CREATED_BAK=1"
)
if exist "%SJ_REPORT_SRC%\" (
    call :copy_reporter
    if errorlevel 1 goto :rollback
)
copy /b /y "%PROXY_DLL%" "%TARGET_DLL%" >nul 2>&1
if errorlevel 1 (
    set "SJ_REASON=dll_copy_failed"
    goto :rollback
)
if defined SJ_RB_DIR rd /s /q "%SJ_RB_DIR%" >nul 2>&1
if exist "%SJ_REPORT_SRC%\" echo Reports include logs, Lua locals, telemetry and minidumps. Disable with STARVEJIT_REPORTS=0.
call :log ok ""
goto :ok

:copy_reporter
if not exist "%SJ_REPORT_DEST%\" (
    mkdir "%SJ_REPORT_DEST%" >nul 2>&1
    if errorlevel 1 (
        set "SJ_REASON=reporter_mkdir_failed"
        exit /b 1
    )
    set "CREATED_REPORT_DIR=1"
) else if defined HAD_REPORTER (
    set "SJ_RB_DIR=%SJ_REPORT_DEST%\.sj-rb"
    if exist "%SJ_REPORT_DEST%\.sj-rb\" rd /s /q "%SJ_REPORT_DEST%\.sj-rb" >nul 2>&1
    mkdir "%SJ_REPORT_DEST%\.sj-rb" >nul 2>&1
    if errorlevel 1 (
        set "SJ_RB_DIR="
        set "SJ_REASON=reporter_backup_mkdir_failed"
        exit /b 1
    )
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_REPORT_DEST%\%%F" copy /b /y "%SJ_REPORT_DEST%\%%F" "%SJ_REPORT_DEST%\.sj-rb\%%F" >nul 2>&1
    )
)
for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
    copy /b /y "%SJ_REPORT_SRC%\%%F" "%SJ_REPORT_DEST%\%%F" >nul 2>&1
    if errorlevel 1 (
        set "COPIED_REPORT=1"
        set "SJ_REASON=reporter_copy_failed_%%F"
        exit /b 1
    )
    set "COPIED_REPORT=1"
)
exit /b 0

:rollback
if defined CREATED_BAK (
    if not exist "%TARGET_DLL%" (
        if exist "%TARGET_DLL%.bak" move /y "%TARGET_DLL%.bak" "%TARGET_DLL%" >nul 2>&1
    ) else (
        if exist "%TARGET_DLL%.bak" del /f /q "%TARGET_DLL%.bak" >nul 2>&1
    )
)
if defined CREATED_REPORT_DIR (
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_REPORT_DEST%\%%F" del /f /q "%SJ_REPORT_DEST%\%%F" >nul 2>&1
    )
    rd "%SJ_REPORT_DEST%" >nul 2>&1
) else if defined SJ_RB_DIR (
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_RB_DIR%\%%F" (
            copy /b /y "%SJ_RB_DIR%\%%F" "%SJ_REPORT_DEST%\%%F" >nul 2>&1
        ) else if exist "%SJ_REPORT_DEST%\%%F" (
            del /f /q "%SJ_REPORT_DEST%\%%F" >nul 2>&1
        )
    )
    rd /s /q "%SJ_RB_DIR%" >nul 2>&1
) else if defined COPIED_REPORT (
    for %%F in (StarveJITReporter.exe dsn.txt reporter.version) do (
        if exist "%SJ_REPORT_DEST%\%%F" del /f /q "%SJ_REPORT_DEST%\%%F" >nul 2>&1
    )
)
call :log rolled_back "%SJ_REASON%"
goto :fail

:invalid
popd
echo [ERROR] Use a standalone StarveJIT x64 build. This DLL is invalid or needs a separate runtime.
call :log failed "%SJ_SRC_CHECK%"
goto :fail

:incomplete
echo [ERROR] Incomplete package. Extract the entire archive and try again.
call :log failed "%SJ_SRC_CHECK%"
goto :fail
:conflict
echo [ERROR] Both a third-party DLL and backup exist. Keeping both.
call :log failed conflict_existing_bak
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
set "SJ_LOG_S=%PROXY_DLL%"
if not defined SJ_LOG_S set "SJ_LOG_S=(none)"
set "SJ_LOG_C=%SJ_SRC_CHECK%"
if not defined SJ_LOG_C set "SJ_LOG_C=not_checked"
>>"%SJ_LOG_DIR%\starvejit_install.log" echo %DATE% %TIME% mode=%SJ_MODE% target="%SJ_LOG_T%" source="%SJ_LOG_S%" source_check=%SJ_LOG_C% result=%~1 reason="%~2" 2>nul
exit /b 0

:fail
echo [ERROR] install failed. Check the folder and close DST before retrying.
if "%~1"=="" pause
exit /b 1
:ok
echo [OK] StarveJIT install complete.
if "%~1"=="" pause
exit /b 0
