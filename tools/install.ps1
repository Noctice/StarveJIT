# StarveJIT Windows x64 One-Line Installer / Uninstaller
# Usage:
#   Install:   irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
#   Uninstall: & ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall
param(
    [switch]$Uninstall,
    [string]$DstDir = ""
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
    if (-not $d -or -not (Test-Path -LiteralPath $d)) { return $null }

    if ((Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "bin64\dontstarve_dedicated_server_nullrenderer_x64.exe"))) {
        return $d
    }
    if ((Test-Path -LiteralPath (Join-Path $d "dontstarve_steam_x64.exe")) -or
        (Test-Path -LiteralPath (Join-Path $d "dontstarve_dedicated_server_nullrenderer_x64.exe"))) {
        return (Split-Path -Parent $d)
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
            if ($d -and (Test-Path -LiteralPath (Join-Path $d "bin\dontstarve_steam.exe"))) {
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

function Find-LocalWorkshopDll([string[]]$Libs) {
    foreach ($l in $Libs) {
        $ugc = Join-Path $l "steamapps\workshop\content\322330"
        if (Test-Path -LiteralPath $ugc) {
            $hits = Get-ChildItem -LiteralPath $ugc -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                $dll = Join-Path $_.FullName "bin64\dbghelp.dll"
                $mi  = Join-Path $_.FullName "modinfo.lua"
                if ((Test-Path -LiteralPath $dll) -and (Test-Path -LiteralPath $mi) -and (Select-String -LiteralPath $mi -Pattern 'name\s*=\s*"StarveJIT"' -Quiet)) {
                    Get-Item -LiteralPath $dll
                }
            } | Sort-Object LastWriteTime -Descending
            if ($hits) { return $hits[0].FullName }
        }
    }
    return $null
}

$libs = Get-SteamLibraries
$only32 = $null
$targets = Find-DstTargets -Libs $libs -Explicit $DstDir -Only32Out ([ref]$only32)

if ((-not $targets -or $targets.Count -eq 0) -and (-not $DstDir)) {
    Write-Host "[INFO] Could not auto-detect Don't Starve Together (64-bit)." -ForegroundColor Yellow
    if ($only32) {
        Write-Host "[WARN] Detected 32-bit DST at '$only32' without bin64\. StarveJIT requires 64-bit DST." -ForegroundColor Yellow
    }
    $picked = Prompt-DstDirInteractive
    if ($picked) {
        $targets = Find-DstTargets -Libs $libs -Explicit $picked -Only32Out ([ref]$only32)
    }
}

if (-not $targets -or $targets.Count -eq 0) {
    Write-Host "[ERROR] Could not locate Don't Starve Together (bin64\dontstarve_steam_x64.exe)." -ForegroundColor Red
    if ($only32) {
        Write-Host "[WARN] Found 32-bit DST at '$only32' without bin64\. Please verify game files / use 64-bit DST in Steam." -ForegroundColor Yellow
    }
    Write-Host "Tip: Pass -DstDir '<path-to-Don't Starve Together>' or download StarveJIT-*-win64-dst.zip from Releases." -ForegroundColor Yellow
    exit 1
}

$reportFiles = @('StarveJITReporter.exe','dsn.txt','reporter.version')
if ($Uninstall) {
    foreach ($t in $targets) {
        $dstDll = Join-Path $t "bin64\dbghelp.dll"
        if (Test-Path -LiteralPath $dstDll) {
            Remove-Item -Force -LiteralPath $dstDll
            Write-Host "[OK] Removed $dstDll" -ForegroundColor Green
        }
        $reportDir = Join-Path $t "bin64\StarveJIT"
        if (Test-Path -LiteralPath (Join-Path $reportDir 'reporter.version')) {
            foreach ($file in $reportFiles) {
                $path = Join-Path $reportDir $file
                if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Force }
            }
            if (-not (Get-ChildItem -LiteralPath $reportDir -Force)) {
                Remove-Item -LiteralPath $reportDir
            }
        }
        $bak = "$dstDll.bak"
        if (Test-Path -LiteralPath $bak) {
            Move-Item -Force -LiteralPath $bak -Destination $dstDll
            Write-Host "[INFO] Restored $bak"
        }
    }
    Write-Host "StarveJIT uninstalled cleanly." -ForegroundColor Green
    exit 0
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
            $expected = ($shaText -split "`n" | Where-Object { $_ -match [regex]::Escape($asset.name) } | Select-Object -First 1)
            if ($expected -and $expected -match '^([0-9a-fA-F]{64})\s+') {
                $want = $matches[1].ToLower()
                $got  = (Get-FileHash -Algorithm SHA256 -Path $zipPath).Hash.ToLower()
                if ($got -ne $want) { throw "SHA-256 mismatch for $($asset.name) (expected $want, got $got)" }
                Write-Host "[OK] SHA-256 verified ($got)" -ForegroundColor Green
            }
        }

        Expand-Archive -Path $zipPath -DestinationPath $tmpDir -Force
        $found = Get-ChildItem -Path $tmpDir -Recurse -Filter "dbghelp.dll" | Select-Object -First 1
        if (-not $found) { throw "dbghelp.dll not found inside archive." }
        $srcDll = $found.FullName
    }

    foreach ($t in $targets) {
        $bin64 = Join-Path $t "bin64"
        $dstDll = Join-Path $bin64 "dbghelp.dll"
        if ((Test-Path -LiteralPath $dstDll) -and (-not (Select-String -LiteralPath $dstDll -Pattern "StarveJIT" -Quiet -ErrorAction SilentlyContinue))) {
            if (-not (Test-Path -LiteralPath "$dstDll.bak")) {
                Copy-Item -Force -LiteralPath $dstDll -Destination "$dstDll.bak"
                Write-Host "[INFO] Backed up existing dbghelp.dll -> dbghelp.dll.bak"
            }
        }
        Copy-Item -Force -LiteralPath $srcDll -Destination $dstDll
        $reportSrc = Join-Path (Split-Path -Parent $srcDll) 'StarveJIT'
        if (Test-Path -LiteralPath (Join-Path $reportSrc 'reporter.version')) {
            $reportDir = Join-Path $bin64 'StarveJIT'
            New-Item -ItemType Directory -Force -Path $reportDir | Out-Null
            foreach ($file in $reportFiles) {
                Copy-Item -LiteralPath (Join-Path $reportSrc $file) -Destination $reportDir -Force
            }
            Write-Host "[INFO] Crash reports include logs, Lua locals, telemetry and minidumps by default. Disable with $reportDir\StarveJITReporter.exe --disable or STARVEJIT_REPORTS=0"
        }
        Write-Host "[OK] Installed StarveJIT -> $dstDll" -ForegroundColor Green
    }

    Write-Host ""
    Write-Host "StarveJIT installation complete! Launch Don't Starve Together via Steam normally." -ForegroundColor Green
} finally {
    Remove-Item -Recurse -Force -LiteralPath $tmpDir -ErrorAction SilentlyContinue
}
