# StarveJIT Windows x64 One-Line Installer / Uninstaller
# Usage:
#   Install:   irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
#   Uninstall: & ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall
param(
    [switch]$Uninstall,
    [string]$DstDir = "",
    [string]$LocalPackage = ""
)

$ErrorActionPreference = "Stop"
$Repo = "f1sherb0y/StarveJIT"

# Ensure TLS 1.2 works on Windows 10 PowerShell 5.1 when downloading from GitHub
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch {}

function Normalize-DstDir([string]$Path) {
    if (-not $Path) { return $null }
    $d = $Path.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
    if (-not $d -or -not (Test-Path -LiteralPath $d -PathType Container)) { return $null }

    if ((Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_dedicated_server_nullrenderer_x64.exe"))) {
        return (Get-Item -LiteralPath $d).FullName
    }
    if ((Split-Path -Leaf $d) -eq "bin64" -and ((Test-Path -LiteralPath (Join-Path $d "dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "dontstarve_dedicated_server_nullrenderer_x64.exe")))) {
        return (Get-Item -LiteralPath $d).Parent.FullName
    }
    return $null
}

function Get-SteamLibraries {
    $roots = New-Object System.Collections.Generic.List[string]
    $seenRoots = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Add-Root([string]$p) {
        if (-not $p) { return }
        $clean = $p.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
        if ($clean -and (Test-Path -LiteralPath $clean) -and $seenRoots.Add($clean)) {
            $roots.Add($clean)
        }
    }

    foreach ($k in "HKCU:\Software\Valve\Steam", "HKLM:\SOFTWARE\WOW6432Node\Valve\Steam", "HKLM:\SOFTWARE\Valve\Steam") {
        try {
            $p = Get-ItemProperty -Path $k -ErrorAction Stop
            if ($p.SteamPath)   { Add-Root $p.SteamPath }
            if ($p.InstallPath) { Add-Root $p.InstallPath }
            if ($p.SteamExe)    { Add-Root (Split-Path -Parent $p.SteamExe) }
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
            foreach ($sub in "Program Files (x86)\Steam", "Program Files\Steam", "Steam", "SteamLibrary", "Games\Steam", "Games\SteamLibrary", "Game\Steam", "Game\SteamLibrary") {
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
        foreach ($relVdf in "steamapps\libraryfolders.vdf", "config\libraryfolders.vdf") {
            $vdf = Join-Path $r $relVdf
            if (Test-Path -LiteralPath $vdf) {
                try {
                    # Always read as UTF-8 so non-ASCII (e.g. Chinese) custom library paths do not mojibake on PS 5.1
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

    return $libs.ToArray()
}

function Find-DstTargets([string[]]$Libs, [string]$Explicit, [ref]$Only32Out) {
    $targets = New-Object System.Collections.Generic.List[string]
    $seen = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    function Try-Add([string]$cand) {
        if (-not $cand) { return }
        $norm = Normalize-DstDir $cand
        if ($norm) {
            if ($seen.Add($norm)) { $targets.Add($norm) }
        } elseif (-not $Only32Out.Value) {
            $d = $cand.Trim().Trim('"').Replace('/', '\').TrimEnd('\')
            if ($d -and (Test-Path -LiteralPath $d) -and (Test-Path -LiteralPath (Join-Path $d "bin\dontstarve_steam.exe"))) {
                $Only32Out.Value = $d
            }
        }
    }

    if ($Explicit) {
        Try-Add $Explicit
        return $targets.ToArray()
    }

    # 1. Direct Steam App Uninstall registry entries (exact install location for any custom library)
    $appKeys = @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330",
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050"
    )
    foreach ($k in $appKeys) {
        try {
            $loc = (Get-ItemProperty -Path $k -ErrorAction Stop).InstallLocation
            if ($loc) { Try-Add $loc }
        } catch {}
    }

    # 2. Scan Steam libraries via appmanifest_*.acf + standard common folder names
    foreach ($l in $Libs) {
        foreach ($appId in "322330", "343050") {
            $acf = Join-Path $l ("steamapps\appmanifest_{0}.acf" -f $appId)
            if (Test-Path -LiteralPath $acf) {
                try {
                    $acfTxt = [IO.File]::ReadAllText($acf, [Text.Encoding]::UTF8)
                    $m = [regex]::Match($acfTxt, '"installdir"\s+"([^"]+)"')
                    if ($m.Success) {
                        Try-Add (Join-Path $l (Join-Path "steamapps\common" $m.Groups[1].Value))
                    }
                } catch {}
            }
        }
        Try-Add (Join-Path $l "steamapps\common\Don't Starve Together")
        Try-Add (Join-Path $l "steamapps\common\Don't Starve Together Dedicated Server")
    }

    return $targets.ToArray()
}

function Prompt-DstDirInteractive {
    if (-not [Environment]::UserInteractive) { return $null }
    try {
        Add-Type -AssemblyName System.Windows.Forms -ErrorAction Stop
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = "Select Don't Starve Together folder (contains bin64) / 请选择饥荒联机版游戏目录"
        $dlg.ShowNewFolderButton = $false
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK -and $dlg.SelectedPath) {
            return $dlg.SelectedPath
        }
    } catch {}
    try {
        $manual = Read-Host "Enter or drag your 'Don't Starve Together' folder path here (leave blank to cancel)"
        if ($manual) { return $manual }
    } catch {}
    return $null
}

function Test-StarveJitProxy([string]$File, [switch]$Installing) {
    if (-not [IO.File]::Exists($File)) { return $false }
    $bytes = [IO.File]::ReadAllBytes($File)
    if ($bytes.Length -lt 64 -or $bytes[0] -ne 77 -or $bytes[1] -ne 90) { return $false }
    $pe = [BitConverter]::ToInt32($bytes, 60)
    if ($pe -lt 0 -or $pe -gt $bytes.Length - 24 -or
        [BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or
        [BitConverter]::ToUInt16($bytes, ($pe+4)) -ne 0x8664) { return $false }
    $text = [Text.Encoding]::ASCII.GetString($bytes)
    if (-not $text.Contains('[StarveJIT pid=') -or -not $text.Contains('Lua 5.1 C API entrypoints redirected')) { return $false }
    if ($Installing -and $text -match '(?i)\x00lib(winpthread-1|gcc_s_seh-1|stdc\+\+-6)\.dll\x00') {
        throw "This StarveJIT DLL requires $($Matches[0].Trim([char]0)). Please use a standalone build. 此版本缺少运行库，请下载修复版。"
    }
    return $true
}

$reportFiles = @('StarveJITReporter.exe','dsn.txt','reporter.version')
function Test-Package([string]$Dll) {
    if (-not (Test-StarveJitProxy $Dll -Installing)) { throw "Invalid StarveJIT Win64 DLL: $Dll" }
    $dir = Join-Path (Split-Path -Parent $Dll) 'StarveJIT'
    if (Test-Path -LiteralPath $dir) {
        foreach ($name in $reportFiles) {
            $path = Join-Path $dir $name
            if (-not [IO.File]::Exists($path) -or (Get-Item -LiteralPath $path).Length -eq 0) {
                throw "Incomplete reporter package. Missing or empty file: $path"
            }
        }
    }
}

function Find-LocalWorkshopDll([string[]]$Libs) {
    foreach ($l in $Libs) {
        $dll = Join-Path $l 'steamapps\workshop\content\322330\3853257361\bin64\dbghelp.dll'
        if ([IO.File]::Exists($dll)) {
            try { Test-Package $dll; return $dll }
            catch { Write-Warning "Skipping incompatible Workshop package. $_" }
        }
    }
}

function Update-StarveJit([string]$Target, [string]$Source) {
    $bin = Join-Path $Target 'bin64'
    $dll = Join-Path $bin 'dbghelp.dll'
    $bak = "$dll.bak"
    $dir = Join-Path $bin 'StarveJIT'
    $hasDll = [IO.File]::Exists($dll)
    $ours = $hasDll -and (Test-StarveJitProxy $dll)
    $hasBackup = [IO.File]::Exists($bak)
    $hasReporter = [IO.File]::Exists((Join-Path $dir 'reporter.version'))
    if ($Uninstall -and -not $ours -and -not $hasReporter) {
        Write-Host "[INFO] No StarveJIT installation at $Target. Existing files kept."
        return
    }
    if (-not $Uninstall -and $hasDll -and -not $ours -and $hasBackup) {
        throw "Both $dll and $bak belong to another installation. Neither was overwritten."
    }
    if ($Uninstall -and $hasDll -and -not $ours) {
        Write-Warning "Keeping unrelated DLL and any backup in $bin"
    }
    $work = Join-Path $bin ('.sj-setup-' + [guid]::NewGuid().ToString('N'))
    $undo = New-Object System.Collections.Generic.List[object]
    $cleanup = $true
    $createdDir = $false
    [void][IO.Directory]::CreateDirectory($work)
    try {
        $files = @()
        if (-not $Uninstall) {
            $reportSrc = Join-Path (Split-Path -Parent $Source) 'StarveJIT'
            if ([IO.Directory]::Exists($reportSrc)) {
                foreach ($name in $reportFiles) {
                    $dest = Join-Path $dir $name
                    if (-not $hasReporter -and [IO.File]::Exists($dest)) {
                        throw "Keeping unrelated file: $dest"
                    }
                    [IO.File]::Copy((Join-Path $reportSrc $name), (Join-Path $work $name))
                    $files += $name
                }
                if (-not [IO.Directory]::Exists($dir)) {
                    [void][IO.Directory]::CreateDirectory($dir)
                    $createdDir = $true
                }
            }
            [IO.File]::Copy($Source, (Join-Path $work 'dbghelp.dll'))
        } elseif ($hasReporter) {
            $files = $reportFiles
        }

        # Journal renames on the same volume. On a locked DLL or helper,
        # restore every earlier change, including the pre-StarveJIT backup.
        function Move-SetupFile([string]$From, [string]$To) {
            [IO.File]::Move($From, $To)
            $undo.Add(@{From=$To; To=$From})
        }
        foreach ($name in $files) {
            $dest = Join-Path $dir $name
            if ([IO.File]::Exists($dest)) { Move-SetupFile $dest (Join-Path $work ("old-" + $name)) }
            if (-not $Uninstall) { Move-SetupFile (Join-Path $work $name) $dest }
        }
        if ($ours) { Move-SetupFile $dll (Join-Path $work 'old-dbghelp.dll') }
        if ($Uninstall) {
            if ($ours -and $hasBackup) { Move-SetupFile $bak $dll }
            if ($hasReporter -and -not (Get-ChildItem -LiteralPath $dir -Force)) {
                [IO.Directory]::Delete($dir)
            }
            Write-Host "[OK] Removed StarveJIT from $Target / 卸载完成"
        } else {
            if ($hasDll -and -not $ours) { Move-SetupFile $dll $bak }
            Move-SetupFile (Join-Path $work 'dbghelp.dll') $dll
            if ($files.Count) {
                Write-Host "Crash reports include logs, Lua locals, runtime data and minidumps by default."
                Write-Host "默认上报日志、Lua 局部变量、运行数据和小型转储。关闭 / Disable: bin64\StarveJIT\StarveJITReporter.exe --disable or STARVEJIT_REPORTS=0"
            }
            Write-Host "[OK] StarveJIT installed / 安装完成 $dll" -ForegroundColor Green
        }
    } catch {
        $failure = $_
        for ($i=$undo.Count-1; $i -ge 0; --$i) {
            try { [IO.File]::Move($undo[$i].From,$undo[$i].To) }
            catch { $cleanup = $false; Write-Warning "Recovery files kept in $work. $_" }
        }
        if ($createdDir -and -not (Get-ChildItem -LiteralPath $dir -Force)) { [IO.Directory]::Delete($dir) }
        throw "Close DST and the reporter, then retry. 请先关闭游戏和上报程序。 $failure"
    } finally {
        if ($cleanup) { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    }
}

if ($LocalPackage) {
    $LocalPackage = (Get-Item -LiteralPath $LocalPackage).FullName
    if (-not $DstDir) {
        # Only walk parents for the two known mod layouts. A ZIP may have
        # been extracted at the drive root, where Join-Path with .. can throw.
        $folder = Get-Item -LiteralPath $LocalPackage
        if ($folder.Parent -and $folder.Parent.Name -eq 'mods') {
            $DstDir = Normalize-DstDir $folder.Parent.Parent.FullName
        } elseif ($folder.FullName -match '\\steamapps\\workshop\\content\\322330\\3853257361$') {
            $library = Join-Path $folder.Parent.Parent.Parent.Parent.FullName 'common'
            foreach ($name in "Don't Starve Together", "Don't Starve Together Dedicated Server") {
                $DstDir = Normalize-DstDir (Join-Path $library $name)
                if ($DstDir) { break }
            }
        }
    }
}
$libs = @()
if (-not $DstDir -or (-not $LocalPackage -and -not $Uninstall)) { $libs = @(Get-SteamLibraries) }
$only32 = $null
$targets = @(Find-DstTargets -Libs $libs -Explicit $DstDir -Only32Out ([ref]$only32))

if ((-not $targets -or $targets.Count -eq 0) -and (-not $DstDir)) {
    Write-Host "[INFO] Could not auto-detect Don't Starve Together (64-bit)." -ForegroundColor Yellow
    if ($only32) {
        Write-Host "[WARN] Detected 32-bit DST at '$only32' without bin64\. StarveJIT requires 64-bit DST." -ForegroundColor Yellow
    }
    $picked = Prompt-DstDirInteractive
    if ($picked) {
        $targets = @(Find-DstTargets -Libs $libs -Explicit $picked -Only32Out ([ref]$only32))
    }
}

if (-not $targets -or $targets.Count -eq 0) {
    Write-Host "[ERROR] Could not locate Don't Starve Together (bin64\dontstarve_steam_x64.exe)." -ForegroundColor Red
    if ($only32) {
        Write-Host "[WARN] Found 32-bit DST at '$only32' without bin64\. Please verify game files / use 64-bit DST in Steam." -ForegroundColor Yellow
    }
    Write-Host "Tip: Pass -DstDir '<path-to-Don't Starve Together>' or download StarveJIT-*-win64-dst.zip from Releases." -ForegroundColor Yellow
    throw "No supported 64-bit game installation found. 未找到 64 位游戏目录。"
}

if ($LocalPackage) {
    # A double-click targets one game, as in the original BAT installer.
    $targets = @($targets[0])
}
if ($Uninstall) {
    foreach ($t in $targets) { Update-StarveJit $t '' }
    return
}

if ($LocalPackage) {
    $srcDll = Join-Path $LocalPackage 'bin64\dbghelp.dll'
    if (-not [IO.File]::Exists($srcDll)) { $srcDll = Join-Path $LocalPackage 'dbghelp.dll' }
    if (-not [IO.File]::Exists($srcDll) -and (Split-Path $LocalPackage -Leaf) -eq 'dst') {
        $srcDll = Join-Path $LocalPackage '..\lib\win64\dbghelp.dll'
    }
    Test-Package $srcDll
    Update-StarveJit $targets[0] $srcDll
    return
}

$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("starvejit_install_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

try {
    $srcDll = Find-LocalWorkshopDll -Libs $libs
    if ($srcDll) {
        Write-Host "[INFO] Found local Steam Workshop StarveJIT DLL: $srcDll" -ForegroundColor Cyan
    } else {
        Write-Host "[INFO] Fetching latest StarveJIT release from GitHub ($Repo)..." -ForegroundColor Cyan
        $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers @{ "User-Agent" = "StarveJIT-Installer" }
        $asset = $rel.assets | Where-Object { $_.name -like "*-win64-dst.zip" } | Select-Object -First 1
        if (-not $asset) { throw "Could not find *-win64-dst.zip in latest GitHub release." }
        $zipPath = Join-Path $tmpDir $asset.name
        Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zipPath -UseBasicParsing

        $shaAsset = $rel.assets | Where-Object { $_.name -eq "SHA256SUMS.txt" } | Select-Object -First 1
        if ($shaAsset) {
            $shaText = (Invoke-WebRequest -Uri $shaAsset.browser_download_url -UseBasicParsing).Content
            if ($shaText -is [byte[]]) { $shaText = [Text.Encoding]::UTF8.GetString($shaText) }
            $expected = ($shaText -split "`n" | Where-Object { $_ -match [regex]::Escape($asset.name) } | Select-Object -First 1)
            if ($expected -and $expected -match '^([0-9a-fA-F]{64})\s+') {
                $want = $matches[1].ToLower()
                $got  = (Get-FileHash -Algorithm SHA256 -Path $zipPath).Hash.ToLower()
                if ($got -ne $want) { throw "SHA-256 mismatch for $($asset.name) (expected $want, got $got)" }
                Write-Host "[OK] SHA-256 verified ($got)" -ForegroundColor Green
            } else { throw "No valid SHA-256 for $($asset.name)" }
        }

        Expand-Archive -LiteralPath $zipPath -DestinationPath $tmpDir -Force
        $found = Get-ChildItem -LiteralPath $tmpDir -Recurse -Filter "dbghelp.dll" | Select-Object -First 1
        if (-not $found) { throw "dbghelp.dll not found inside archive." }
        $srcDll = $found.FullName
    }

    Test-Package $srcDll
    foreach ($t in $targets) { Update-StarveJit $t $srcDll }

    Write-Host ""
    Write-Host "StarveJIT installation complete! Launch Don't Starve Together via Steam normally." -ForegroundColor Green
} finally {
    Remove-Item -Recurse -Force -LiteralPath $tmpDir -ErrorAction SilentlyContinue
}
