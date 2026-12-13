@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul 2>&1

title StarveJIT Windows x64 Uninstaller

set "SCRIPT_DIR=%~dp0"
set "DST_DIR="
set "RAW_ARG=%~1"

if defined RAW_ARG (
    call :normalize_dst "%RAW_ARG%"
    if not defined DST_DIR (
        echo [ERROR] Not a valid 64-bit DST directory: "%RAW_ARG%"
        echo [错误] 传入的路径不是有效的 64 位饥荒联机版目录: "%RAW_ARG%"
        goto :fail
    )
)

rem 1. If running from <DST>\mods\<mod>\, resolve <DST> directly
if not defined DST_DIR (
    for %%R in ("%SCRIPT_DIR%..\.." "%SCRIPT_DIR%..\..\.." "%SCRIPT_DIR%..") do (
        if not defined DST_DIR call :normalize_dst "%%~fR"
    )
)

rem 2. Auto-detect via Steam App 322330 registry, libraryfolders.vdf (UTF-8),
rem    running steam.exe, and all local drives using embedded PowerShell helper.
if not defined DST_DIR (
    set "SJ_SELF=%~f0"
    set "SJ_MODE=detect"
    set "SJ_OUT=%TEMP%\starvejit_uninstall_detect_%RANDOM%_%RANDOM%.txt"
    if exist "!SJ_OUT!" del /f /q "!SJ_OUT!" >nul 2>&1
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$c=[IO.File]::ReadAllText($env:SJ_SELF,[Text.Encoding]::UTF8);$m='#__STARVEJIT_'+'PS__';$i=$c.LastIndexOf($m);if($i -ge 0){[scriptblock]::Create($c.Substring($i)).Invoke()}" >nul 2>&1
    if exist "!SJ_OUT!" (
        for /f "usebackq tokens=1,* delims=|" %%A in ("!SJ_OUT!") do (
            if "%%A"=="FOUND" if not defined DST_DIR set "DST_DIR=%%B"
        )
        del /f /q "!SJ_OUT!" >nul 2>&1
    )
)

rem 3. Pure-batch fallback (if PowerShell is disabled/restricted)
if not defined DST_DIR (
    for %%K in (
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330"
        "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
        "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    ) do (
        if not defined DST_DIR (
            for /f "tokens=2,*" %%A in ('reg query %%K /v InstallLocation 2^>nul ^| findstr /i "InstallLocation"') do (
                if not defined DST_DIR call :normalize_dst "%%B"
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

rem 4. Interactive fallback when double-clicked (no CLI arg)
if not defined DST_DIR if "%~1"=="" (
    echo [INFO] Could not auto-detect Don't Starve Together ^(64-bit^).
    echo [提示] 未自动找到 64 位《饥荒联机版》目录。
    echo Opening folder picker... Please select your "Don't Starve Together" folder.
    echo 正在打开文件夹选择框，请选择你的 "Don't Starve Together" 游戏根目录...
    set "SJ_SELF=%~f0"
    set "SJ_MODE=pick"
    set "SJ_OUT=%TEMP%\starvejit_uninstall_pick_%RANDOM%_%RANDOM%.txt"
    if exist "!SJ_OUT!" del /f /q "!SJ_OUT!" >nul 2>&1
    powershell -NoProfile -STA -ExecutionPolicy Bypass -Command "$c=[IO.File]::ReadAllText($env:SJ_SELF,[Text.Encoding]::UTF8);$m='#__STARVEJIT_'+'PS__';$i=$c.LastIndexOf($m);if($i -ge 0){[scriptblock]::Create($c.Substring($i)).Invoke()}" >nul 2>&1
    if exist "!SJ_OUT!" (
        for /f "usebackq delims=" %%D in ("!SJ_OUT!") do (
            if not defined DST_DIR call :normalize_dst "%%D"
        )
        del /f /q "!SJ_OUT!" >nul 2>&1
    )
    if not defined DST_DIR (
        echo.
        echo You can also drag the "Don't Starve Together" folder into this window and press Enter:
        echo 你也可以直接把 "Don't Starve Together" 文件夹拖进本窗口，然后按回车（留空取消）：
        set "USER_INPUT="
        set /p "USER_INPUT=> "
        if defined USER_INPUT (
            set "USER_INPUT=!USER_INPUT:"=!"
            if defined USER_INPUT call :normalize_dst "!USER_INPUT!"
        )
    )
)

if not defined DST_DIR (
    echo [ERROR] Could not locate Don't Starve Together directory.
    echo [错误] 未找到饥荒联机版目录，请将游戏目录拖到本脚本上运行，或手动删除游戏目录下的 bin64\dbghelp.dll。
    goto :fail
)

set "TARGET_DLL=%DST_DIR%\bin64\dbghelp.dll"

echo ========================================================================
echo   StarveJIT v1.1.2 - Windows x64 Uninstaller / 卸载程序
echo ========================================================================
echo Target / 目标目录: %DST_DIR%\bin64
echo.

if exist "%TARGET_DLL%" (
    del /f /q "%TARGET_DLL%" >nul 2>&1
    if exist "%TARGET_DLL%" (
        echo [ERROR] Could not remove dbghelp.dll. Please close DST first and retry.
        echo [错误] 删除 dbghelp.dll 失败！请先完全关闭游戏后再重试。
        goto :fail
    )
    echo [OK] Removed %TARGET_DLL%
    echo [成功] 已移除 StarveJIT 代理文件。
) else (
    echo [INFO] StarveJIT dbghelp.dll is not installed in %DST_DIR%\bin64.
    echo [信息] 目标目录中未安装 StarveJIT。
)

set "SJ_REPORT_DEST=%DST_DIR%\bin64\StarveJIT"
if exist "!SJ_REPORT_DEST!\reporter.version" (
    for %%F in (StarveJITReporter.exe LICENSE-sentry.txt dsn.txt reporter.version) do (
        if exist "!SJ_REPORT_DEST!\%%F" (
            del /f /q "!SJ_REPORT_DEST!\%%F"
            if errorlevel 1 goto :fail
        )
    )
    rd "!SJ_REPORT_DEST!" 2>nul
)

if exist "%TARGET_DLL%.bak" (
    move /y "%TARGET_DLL%.bak" "%TARGET_DLL%" >nul
    echo [INFO] Restored backup dbghelp.dll.bak -^> dbghelp.dll
    echo [信息] 已恢复备份文件 dbghelp.dll.bak
)

echo.
echo StarveJIT uninstalled cleanly. / 卸载完成。
echo ========================================================================
if "%~1"=="" pause
exit /b 0

:normalize_dst
set "CAND=%~1"
if not defined CAND exit /b 0
set "CAND=%CAND:"=%"
if "%CAND:~-1%"=="\" set "CAND=%CAND:~0,-1%"
if exist "%CAND%\bin64\dontstarve_steam_x64.exe" (
    set "DST_DIR=%CAND%"
    exit /b 0
)
if exist "%CAND%\bin64\dontstarve_dedicated_server_nullrenderer_x64.exe" (
    set "DST_DIR=%CAND%"
    exit /b 0
)
if exist "%CAND%\dontstarve_steam_x64.exe" (
    for %%P in ("%CAND%\..") do set "DST_DIR=%%~fP"
    exit /b 0
)
if exist "%CAND%\dontstarve_dedicated_server_nullrenderer_x64.exe" (
    for %%P in ("%CAND%\..") do set "DST_DIR=%%~fP"
    exit /b 0
)
exit /b 0

:fail
echo.
if "%~1"=="" pause
exit /b 1

#__STARVEJIT_PS__
$ErrorActionPreference = 'SilentlyContinue'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$outFile = $env:SJ_OUT
$mode = $env:SJ_MODE

if ($mode -eq 'pick') {
    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = "Select Don't Starve Together folder (contains bin64) / 请选择饥荒联机版游戏目录（包含 bin64 文件夹）"
    $dlg.ShowNewFolderButton = $false
    if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK -and $dlg.SelectedPath) {
        [IO.File]::WriteAllText($outFile, $dlg.SelectedPath, $utf8NoBom)
    }
    return
}

$found = $null

function Test-DstDir([string]$dir) {
    if (-not $dir) { return $false }
    $d = $dir.Trim().Trim('"').TrimEnd('\', '/')
    if (-not $d -or -not (Test-Path -LiteralPath $d)) { return $false }
    if ((Test-Path -LiteralPath (Join-Path $d 'bin64\dontstarve_steam_x64.exe')) -or
        (Test-Path -LiteralPath (Join-Path $d 'bin64\dontstarve_dedicated_server_nullrenderer_x64.exe'))) {
        $script:found = $d
        return $true
    }
    return $false
}

$appKeys = @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330',
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050'
)
foreach ($k in $appKeys) {
    try {
        $loc = (Get-ItemProperty -Path $k -ErrorAction Stop).InstallLocation
        if (Test-DstDir $loc) { break }
    } catch {}
}

if (-not $found) {
    $roots = New-Object System.Collections.Generic.List[string]
    $seenRoots = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Add-Root([string]$p) {
        if (-not $p) { return }
        $clean = $p.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
        if ($clean -and (Test-Path -LiteralPath $clean) -and $seenRoots.Add($clean)) {
            $roots.Add($clean)
        }
    }

    foreach ($k in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam') {
        try {
            $prop = Get-ItemProperty -Path $k -ErrorAction Stop
            if ($prop.SteamPath)   { Add-Root $prop.SteamPath }
            if ($prop.InstallPath) { Add-Root $prop.InstallPath }
            if ($prop.SteamExe)    { Add-Root (Split-Path -Parent $prop.SteamExe) }
        } catch {}
    }

    try {
        Get-Process -Name steam -ErrorAction SilentlyContinue | ForEach-Object {
            if ($_.Path) { Add-Root (Split-Path -Parent $_.Path) }
        }
    } catch {}

    foreach ($drv in [IO.DriveInfo]::GetDrives()) {
        if ($drv.IsReady -and ($drv.DriveType -eq 'Fixed' -or $drv.DriveType -eq 'Removable')) {
            $r = $drv.RootDirectory.FullName
            foreach ($sub in 'Program Files (x86)\Steam', 'Program Files\Steam', 'Steam', 'SteamLibrary', 'Games\Steam', 'Games\SteamLibrary', 'Game\Steam', 'Game\SteamLibrary') {
                Add-Root (Join-Path $r $sub)
            }
        }
    }

    $libs = New-Object System.Collections.Generic.List[string]
    $seenLibs = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Add-Lib([string]$p) {
        if (-not $p) { return }
        $clean = $p.Trim().Trim('"').Replace('\\', '\').Replace('/', '\').TrimEnd('\')
        if ($clean -and (Test-Path -LiteralPath $clean) -and $seenLibs.Add($clean)) {
            $libs.Add($clean)
        }
    }

    foreach ($r in $roots) {
        Add-Lib $r
        foreach ($relVdf in 'steamapps\libraryfolders.vdf', 'config\libraryfolders.vdf') {
            $vdf = Join-Path $r $relVdf
            if (Test-Path -LiteralPath $vdf) {
                try {
                    $txt = [IO.File]::ReadAllText($vdf, [Text.Encoding]::UTF8)
                    foreach ($m in [regex]::Matches($txt, '"path"\s+"([^"]+)"')) {
                        Add-Lib $m.Groups[1].Value
                    }
                    foreach ($m in [regex]::Matches($txt, '(?m)^\s*"\d+"\s+"([A-Za-z]:[^"]+)"')) {
                        Add-Lib $m.Groups[1].Value
                    }
                } catch {}
            }
        }
    }

    foreach ($lib in $libs) {
        foreach ($appId in '322330', '343050') {
            $acf = Join-Path $lib ("steamapps\appmanifest_{0}.acf" -f $appId)
            if (Test-Path -LiteralPath $acf) {
                try {
                    $acfTxt = [IO.File]::ReadAllText($acf, [Text.Encoding]::UTF8)
                    $m = [regex]::Match($acfTxt, '"installdir"\s+"([^"]+)"')
                    if ($m.Success) {
                        if (Test-DstDir (Join-Path $lib (Join-Path 'steamapps\common' $m.Groups[1].Value))) { break }
                    }
                } catch {}
            }
        }
        if ($found) { break }
        if (Test-DstDir (Join-Path $lib "steamapps\common\Don't Starve Together")) { break }
        if (Test-DstDir (Join-Path $lib "steamapps\common\Don't Starve Together Dedicated Server")) { break }
    }
}

if ($found -and $outFile) {
    [IO.File]::WriteAllText($outFile, "FOUND|$found", $utf8NoBom)
}
