@echo off
setlocal EnableExtensions EnableDelayedExpansion
chcp 65001 >nul 2>&1

title StarveJIT Windows x64 Installer

set "SCRIPT_DIR=%~dp0"
set "PROXY_DLL="

if exist "%SCRIPT_DIR%bin64\dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%bin64\dbghelp.dll"
if not defined PROXY_DLL if exist "%SCRIPT_DIR%dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%dbghelp.dll"
if not defined PROXY_DLL if exist "%SCRIPT_DIR%..\lib\win64\dbghelp.dll" set "PROXY_DLL=%SCRIPT_DIR%..\lib\win64\dbghelp.dll"

if not defined PROXY_DLL (
    echo [ERROR] dbghelp.dll not found next to this script.
    echo [错误] 未找到 dbghelp.dll，请确认压缩包或创意工坊模组文件完整。
    goto :fail
)

set "DST_DIR="
set "ONLY32_DIR="
set "RAW_ARG=%~1"

if defined RAW_ARG (
    call :normalize_dst "%RAW_ARG%"
    if not defined DST_DIR (
        echo [ERROR] Not a valid 64-bit DST directory: "%RAW_ARG%"
        echo [错误] 传入的路径不是有效的 64 位饥荒联机版目录: "%RAW_ARG%"
        goto :check_only32_and_fail
    )
)

rem 1. If running from <DST>\mods\<mod>\, resolve <DST> directly
if not defined DST_DIR (
    for %%R in ("%SCRIPT_DIR%..\.." "%SCRIPT_DIR%..\..\.." "%SCRIPT_DIR%..") do (
        if not defined DST_DIR call :normalize_dst "%%~fR"
    )
)

rem 2. Auto-detect via Steam App 322330 registry, Steam libraryfolders.vdf (UTF-8),
rem    running steam.exe, and all local drives using embedded PowerShell helper.
if not defined DST_DIR (
    set "SJ_SELF=%~f0"
    set "SJ_MODE=detect"
    set "SJ_OUT=%TEMP%\starvejit_detect_%RANDOM%_%RANDOM%.txt"
    if exist "!SJ_OUT!" del /f /q "!SJ_OUT!" >nul 2>&1
    powershell -NoProfile -ExecutionPolicy Bypass -Command "$c=[IO.File]::ReadAllText($env:SJ_SELF,[Text.Encoding]::UTF8);$m='#__STARVEJIT_'+'PS__';$i=$c.LastIndexOf($m);if($i -ge 0){[scriptblock]::Create($c.Substring($i)).Invoke()}" >nul 2>&1
    if exist "!SJ_OUT!" (
        for /f "usebackq tokens=1,* delims=|" %%A in ("!SJ_OUT!") do (
            if "%%A"=="FOUND" if not defined DST_DIR set "DST_DIR=%%B"
            if "%%A"=="ONLY32" if not defined ONLY32_DIR set "ONLY32_DIR=%%B"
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
    echo [提示] 未自动找到 64 位《饥荒联机版》目录（可能使用了自定义或绿色版路径）。
    if defined ONLY32_DIR (
        echo [WARN] Found 32-bit DST at: "%ONLY32_DIR%"
        echo [警告] 检测到 32 位目录 "%ONLY32_DIR%"，但缺少 bin64\dontstarve_steam_x64.exe。
        echo        请先在 Steam 中验证游戏完整性或切换为 64 位版本。
    )
    echo.
    echo Opening folder picker... Please select your "Don't Starve Together" folder.
    echo 正在打开文件夹选择框，请选择你的 "Don't Starve Together" 游戏根目录...
    set "SJ_SELF=%~f0"
    set "SJ_MODE=pick"
    set "SJ_OUT=%TEMP%\starvejit_pick_%RANDOM%_%RANDOM%.txt"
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
    echo [ERROR] Could not locate Don't Starve Together ^(bin64\dontstarve_steam_x64.exe^).
    echo [错误] 未找到有效的 64 位《饥荒联机版》目录。
    goto :check_only32_and_fail
)

set "BIN64_DIR=%DST_DIR%\bin64"
set "TARGET_DLL=%BIN64_DIR%\dbghelp.dll"

echo ========================================================================
echo   StarveJIT v1.1.2 - Windows x64 Installer / 安装程序
echo ========================================================================
echo Source / 源文件: %PROXY_DLL%
echo Target / 目标目录: %BIN64_DIR%
echo.

rem Non-destructive backup if an unrelated dbghelp.dll already exists
if exist "%TARGET_DLL%" (
    findstr /m /c:"StarveJIT" "%TARGET_DLL%" >nul 2>&1
    if errorlevel 1 (
        if not exist "%TARGET_DLL%.bak" (
            copy /y "%TARGET_DLL%" "%TARGET_DLL%.bak" >nul
            echo [INFO] Backed up existing dbghelp.dll -^> dbghelp.dll.bak
            echo [信息] 已备份原有 dbghelp.dll 为 dbghelp.dll.bak
        )
    )
)

copy /y "%PROXY_DLL%" "%TARGET_DLL%" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy dbghelp.dll. Please close DST first and retry.
    echo [错误] 复制 dbghelp.dll 失败！请先完全关闭游戏后再重试。
    goto :fail
)

rem The reporter is enabled by default. Preserve the local opt-out on upgrade.
for %%D in ("%PROXY_DLL%") do set "SJ_REPORT_SRC=%%~dpDStarveJIT"
set "SJ_REPORT_DEST=%BIN64_DIR%\StarveJIT"
if exist "!SJ_REPORT_SRC!\reporter.version" (
    if not exist "!SJ_REPORT_DEST!\" mkdir "!SJ_REPORT_DEST!"
    for %%F in (StarveJITReporter.exe reporter.version dsn.txt) do (
        copy /y "!SJ_REPORT_SRC!\%%F" "!SJ_REPORT_DEST!\%%F" >nul
        if errorlevel 1 goto :fail
    )
    echo [INFO] Crash reports include logs, Lua locals, runtime data and minidumps by default.
    echo [INFO] Disable with bin64\StarveJIT\StarveJITReporter.exe --disable or STARVEJIT_REPORTS=0
    echo [信息] 默认上报日志、Lua 局部变量、运行数据和小型转储，关闭请运行 bin64\StarveJIT\StarveJITReporter.exe
)
echo [OK] Installed StarveJIT successfully!
echo [成功] StarveJIT 安装完成！
echo.
echo Launch Don't Starve Together via Steam normally.
echo 现在直接从 Steam 正常启动《饥荒联机版》即可生效（客户端与自建房/专用服均自动启用）。
echo.
echo Note: When DST updates to a new build, StarveJIT automatically bypasses
echo       injection safely until an updated release is installed.
echo 提示：游戏大版本更新时，StarveJIT 会自动安全跳过注入，不会导致游戏崩溃。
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
if exist "%CAND%\bin\dontstarve_steam.exe" (
    if not defined ONLY32_DIR set "ONLY32_DIR=%CAND%"
)
exit /b 0

:check_only32_and_fail
if defined ONLY32_DIR (
    echo.
    echo [WARN] Detected 32-bit DST at "%ONLY32_DIR%" without bin64\.
    echo [警告] 检测到 32 位目录 "%ONLY32_DIR%"，但未找到 bin64\。
    echo        StarveJIT only supports 64-bit DST. Please verify game files in Steam.
    echo        StarveJIT 仅支持 64 位《饥荒联机版》，请在 Steam 中验证游戏文件完整性。
)
echo.
echo Manual install / 手动安装方法:
echo   1. In Steam: Right-click Don't Starve Together -^> Manage -^> Browse local files
echo      在 Steam 中右键《饥荒联机版》-^> 管理 -^> 浏览本地文件
echo   2. Copy dbghelp.dll and the entire StarveJIT folder into "bin64".
echo      将本目录中的 dbghelp.dll 和整个 StarveJIT 目录复制到游戏目录的 bin64 文件夹中。
echo   Or drag the "Don't Starve Together" folder onto "%~nx0".
echo   或者直接把 "Don't Starve Together" 文件夹拖到 %~nx0 图标上。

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
$only32 = $null

function Test-DstDir([string]$dir) {
    if (-not $dir) { return $false }
    $d = $dir.Trim().Trim('"').TrimEnd('\', '/')
    if (-not $d -or -not (Test-Path -LiteralPath $d)) { return $false }
    if ((Test-Path -LiteralPath (Join-Path $d 'bin64\dontstarve_steam_x64.exe')) -or
        (Test-Path -LiteralPath (Join-Path $d 'bin64\dontstarve_dedicated_server_nullrenderer_x64.exe'))) {
        $script:found = $d
        return $true
    }
    if (-not $script:only32 -and (Test-Path -LiteralPath (Join-Path $d 'bin\dontstarve_steam.exe'))) {
        $script:only32 = $d
    }
    return $false
}

# 1. Direct Steam App Uninstall registry entries (works for any custom library or folder)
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

# 2. Steam roots (registry + running steam.exe + all fixed/removable drives) -> libraryfolders.vdf (UTF-8)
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

$lines = New-Object System.Collections.Generic.List[string]
if ($found)  { $lines.Add("FOUND|$found") }
if ($only32) { $lines.Add("ONLY32|$only32") }
if ($lines.Count -gt 0 -and $outFile) {
    [IO.File]::WriteAllText($outFile, ($lines -join "`r`n"), $utf8NoBom)
}
