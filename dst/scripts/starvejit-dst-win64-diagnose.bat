@echo off
setlocal EnableExtensions DisableDelayedExpansion
chcp 65001 >nul 2>&1

title StarveJIT Windows Diagnostics

set "SJ_SELF=%~f0"
set "SJ_DIAG_DST_ARG="
set "SJ_DIAG_NOTE="
set "SJ_DIAG_NO_PAUSE="
set "SJ_DIAG_NO_UPLOAD="
set "SJ_DIAG_SAVE_PATH="
set "SJ_BASIC_MODE="

:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="--no-pause" (
    set "SJ_DIAG_NO_PAUSE=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--no-upload" (
    set "SJ_DIAG_NO_UPLOAD=1"
    shift
    goto :parse_args
)
if /i "%~1"=="--note" (
    set "SJ_DIAG_NOTE=%~2"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="--out" (
    set "SJ_DIAG_SAVE_PATH=%~2"
    shift
    shift
    goto :parse_args
)
if /i "%~1"=="-h" goto :show_help
if /i "%~1"=="--help" goto :show_help
if not defined SJ_DIAG_DST_ARG set "SJ_DIAG_DST_ARG=%~1"
shift
goto :parse_args

:show_help
echo Usage: %~nx0 [DST_DIR] [--note "symptom"] [--no-upload] [--no-pause] [--out FILE]
echo Uploads system details and logs to Sentry unless --no-upload is set.
exit /b 0

:args_done
rem Keep the cmd.exe launcher ASCII-only. PowerShell handles localized console text.
set "SJ_DIAG_WORK=%TEMP%\starvejit_diag_%RANDOM%_%RANDOM%"
mkdir "%SJ_DIAG_WORK%" >nul 2>&1
set "SJ_PS_DONE=%SJ_DIAG_WORK%\ps_done.flag"

set "SJ_PS_EXE="
if exist "%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe" set "SJ_PS_EXE=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
if not defined SJ_PS_EXE (
    if exist "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" (
        set "SJ_PS_EXE=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
    )
)
if not defined SJ_PS_EXE (
    where pwsh.exe >nul 2>&1 && set "SJ_PS_EXE=pwsh.exe"
)

if not defined SJ_PS_EXE goto :basic
"%SJ_PS_EXE%" -NoProfile -ExecutionPolicy Bypass -Command "$c=[IO.File]::ReadAllText($env:SJ_SELF,[Text.Encoding]::UTF8);$m='#__STARVEJIT_'+'PS__';$i=$c.LastIndexOf($m);if($i -ge 0){[scriptblock]::Create($c.Substring($i)).Invoke()}"
set "SJ_EXIT=%ERRORLEVEL%"
if exist "%SJ_PS_DONE%" goto :cleanup_and_exit

:basic
rem --- Pure-batch fallback if PowerShell is unavailable or blocked by policy ---
echo StarveJIT - Basic diagnostics ^(PowerShell unavailable^)
if not defined SJ_DIAG_NO_UPLOAD echo System details and logs will be uploaded to Sentry.
if not defined SJ_DIAG_NOTE if not defined SJ_DIAG_NO_PAUSE set /p "SJ_DIAG_NOTE=Describe the problem or press Enter to skip: "
call :batch_fallback
set "SJ_EXIT=%ERRORLEVEL%"

:cleanup_and_exit
if exist "%SJ_DIAG_WORK%" rmdir /s /q "%SJ_DIAG_WORK%" >nul 2>&1
if not defined SJ_DIAG_NO_PAUSE (
    if defined SJ_BASIC_MODE (pause) else (pause >nul)
)
exit /b %SJ_EXIT%

:batch_fallback
set "SJ_BASIC_MODE=1"
set "FB_REPORT=%SJ_DIAG_SAVE_PATH%"
if not defined FB_REPORT (
    if exist "%USERPROFILE%\Desktop" (
        set "FB_REPORT=%USERPROFILE%\Desktop\starvejit-diagnosis-fallback.txt"
    ) else (
        set "FB_REPORT=%TEMP%\starvejit-diagnosis-fallback.txt"
    )
)
call :batch_fallback_body > "%FB_REPORT%" 2>&1

if not defined SJ_DIAG_NO_UPLOAD (
    where curl.exe >nul 2>&1
    if not errorlevel 1 call :batch_fallback_upload "%FB_REPORT%"
)

echo Local report: "%FB_REPORT%"
exit /b 0

:batch_fallback_body
echo === StarveJIT Windows x64 Diagnostics (Pure-Batch Fallback) ===
echo Date/Time: %DATE% %TIME%
set SJ_DIAG_NOTE 2>nul
set SJ_DIAG_DST_ARG 2>nul
echo.
echo --- OS ^& Environment ---
ver
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v ProductName 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v DisplayVersion 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v ReleaseId 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v CurrentBuild 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v UBR 2>nul
echo PROCESSOR_ARCHITECTURE=%PROCESSOR_ARCHITECTURE%
echo PROCESSOR_ARCHITEW6432=%PROCESSOR_ARCHITEW6432%
echo TEMP=%TEMP%
echo LOCALAPPDATA=%LOCALAPPDATA%
set STARVEJIT_ 2>nul
echo.
echo --- Steam / DST Registry ---
reg query "HKCU\Software\Valve\Steam" /v SteamPath 2>nul
reg query "HKLM\SOFTWARE\WOW6432Node\Valve\Steam" /v InstallPath 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330" /v InstallLocation 2>nul
reg query "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330" /v InstallLocation 2>nul
reg query "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050" /v InstallLocation 2>nul
reg query "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050" /v InstallLocation 2>nul
echo.
echo --- System32 dbghelp.dll ---
dir "%SystemRoot%\System32\dbghelp.dll" 2>nul
echo.
echo --- Running Processes ---
tasklist /fo table 2>nul
echo.
echo --- StarveJIT Injector Log ---
if exist "%TEMP%\starvejit_dst.log" (
    type "%TEMP%\starvejit_dst.log"
) else (
    echo ^(not found: %TEMP%\starvejit_dst.log^)
)
echo.
echo --- StarveJIT Installer Log ---
if exist "%TEMP%\starvejit_install.log" (
    type "%TEMP%\starvejit_install.log"
) else (
    echo ^(not found: %TEMP%\starvejit_install.log^)
)
echo.
echo --- Windows Application Error Events (1000/1001) ---
wevtutil qe Application /q:"*[System[(EventID=1000 or EventID=1001)]]" /c:10 /rd:true /f:text 2>nul
if defined SJ_DIAG_DST_ARG if exist "%SJ_DIAG_DST_ARG%\bin64" (
    echo.
    echo --- DST bin64 Directory ---
    dir "%SJ_DIAG_DST_ARG%\bin64" 2>nul
    if exist "%SJ_DIAG_DST_ARG%\bin64\StarveJIT" dir "%SJ_DIAG_DST_ARG%\bin64\StarveJIT" 2>nul
    if exist "%SJ_DIAG_DST_ARG%\bin\dbghelp.dll" (
        echo [WARN] bin\dbghelp.dll EXISTS in 32-bit folder!
        dir "%SJ_DIAG_DST_ARG%\bin\dbghelp.dll" 2>nul
    )
)
exit /b 0

:batch_fallback_upload
if defined SENTRY_DSN if not defined SJ_DIAG_FB_URL exit /b 0
set "FB_ENV=%SJ_DIAG_WORK%\fb.envelope"
set "FB_JS=%SJ_DIAG_WORK%\mk_env.js"
set "FB_EID=fb%RANDOM%%RANDOM%%RANDOM%40008000%RANDOM%%RANDOM%000000000000000000000000"
set "FB_EID=%FB_EID:~0,32%"
set "FB_SENV=production"
if defined SENTRY_ENVIRONMENT set "FB_SENV=%SENTRY_ENVIRONMENT%"
set "FB_URL=https://sentry.io/api/4512590054490112/envelope/"
if defined SJ_DIAG_FB_URL set "FB_URL=%SJ_DIAG_FB_URL%"
set "FB_AUTH=Sentry sentry_version=7, sentry_key=424d44c0c132cfd93d926effa825c44e, sentry_client=starvejit-diagnose/1.2.5"
for %%F in ("%~1") do set "FB_LEN=%%~zF"
echo var fso=new ActiveXObject("Scripting.FileSystemObject"),a=WScript.Arguments;> "%FB_JS%"
echo var ev='{"event_id":"'+a.Item(0)+'","level":"warning","platform":"other","release":"starvejit@1.2.5","environment":"'+a.Item(1)+'","message":"StarveJIT Windows diagnosis - pure-batch fallback","tags":{"tool":"diagnose","dst.platform":"windows","primary_issue":"POWERSHELL_UNAVAILABLE"},"fingerprint":["StarveJITDiagnose","POWERSHELL_UNAVAILABLE"]}';>> "%FB_JS%"
echo var h='{"event_id":"'+a.Item(0)+'"}\n{"type":"event","length":'+ev.length+'}\n'+ev+'\n{"type":"attachment","filename":"diagnosis-report.txt","attachment_type":"event.attachment","content_type":"text/plain","length":'+a.Item(2)+'}\n';>> "%FB_JS%"
echo var f=fso.CreateTextFile(a.Item(3),true,false);f.Write(h);f.Close();>> "%FB_JS%"
echo var n=fso.CreateTextFile(a.Item(4),true,false);n.Write('\n');n.Close();>> "%FB_JS%"
cscript //nologo "%FB_JS%" "%FB_EID%" "%FB_SENV%" "%FB_LEN%" "%FB_ENV%" "%FB_ENV%.nl" >nul 2>&1
if not exist "%FB_ENV%" exit /b 0
copy /b "%FB_ENV%"+"%~1"+"%FB_ENV%.nl" "%FB_ENV%.out" >nul 2>&1
if not errorlevel 1 (
    curl.exe -sS -m 20 --fail -X POST -H "Content-Type: application/x-sentry-envelope" -H "X-Sentry-Auth: %FB_AUTH%" --data-binary "@%FB_ENV%.out" "%FB_URL%" >nul 2>&1
    if not errorlevel 1 (
        echo Report ID: %FB_EID%
    )
)
exit /b 0

#__STARVEJIT_PS__
$ErrorActionPreference = 'SilentlyContinue'
try { [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding($false) } catch {}

$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$SJ_RELEASE = '1.2.5'
$DEFAULT_DSN = 'https://424d44c0c132cfd93d926effa825c44e@sentry.io/4512590054490112'

# Expected Steam Build 765779 Win64 PE fingerprints (matches dst/sj_dst_inject_win64.c)
$EXP_CLIENT_TS   = [uint32]0x6b0f537a
$EXP_CLIENT_SIZE = [uint32]0x00773000
$EXP_CLIENT_EP   = [uint32]0x004acb7c
$EXP_SERVER_TS   = [uint32]0x6b0f53a4
$EXP_SERVER_SIZE = [uint32]0x006d4000
$EXP_SERVER_EP   = [uint32]0x0043a0ac

$workDir   = $env:SJ_DIAG_WORK
$psDoneFlg = $env:SJ_PS_DONE
$dstArg    = $env:SJ_DIAG_DST_ARG
$userNote  = $env:SJ_DIAG_NOTE
$noUpload  = ($env:SJ_DIAG_NO_UPLOAD -eq '1')
$savePath  = $env:SJ_DIAG_SAVE_PATH

# Windows PowerShell may use an English UI on a Chinese system.
$lang = if ($env:SJ_DIAG_LANG) { $env:SJ_DIAG_LANG } else { [Globalization.CultureInfo]::CurrentCulture.Name }
function Get-DiagText([string]$zh, [string]$en) {
    if ($lang -match '^zh') { return $zh }
    return $en
}

Write-Host (Get-DiagText "StarveJIT $SJ_RELEASE 诊断" "StarveJIT $SJ_RELEASE Diagnostics")
if ($noUpload) {
    Write-Host (Get-DiagText '离线模式，仅保存到本机。' 'Offline mode. The report stays on this PC.')
} else {
    Write-Host (Get-DiagText '系统信息和日志将上传至 Sentry。' 'System details and logs will be sent to Sentry.')
}
if (-not $userNote -and -not $env:SJ_DIAG_NO_PAUSE) {
    $userNote = Read-Host (Get-DiagText '问题描述（回车跳过）' 'Describe the problem or press Enter to skip')
}
Write-Host (Get-DiagText '正在诊断…' 'Running diagnostics...')

if (-not $workDir) { $workDir = Join-Path ([IO.Path]::GetTempPath()) ('starvejit_diag_' + [Guid]::NewGuid().ToString('N').Substring(0,8)) }
if (-not (Test-Path -LiteralPath $workDir)) { New-Item -ItemType Directory -Path $workDir -Force | Out-Null }

# --- JSON helpers (PS 2.0 compatible, zero ConvertTo-Json dependency) ---
function Escape-Json([string]$s) {
    if ($null -eq $s) { return '""' }
    $sb = New-Object System.Text.StringBuilder($s.Length + 16)
    [void]$sb.Append('"')
    $len = $s.Length
    for ($i = 0; $i -lt $len; $i++) {
        $ch = $s[$i]
        $code = [int][char]$ch
        if ($code -eq 34) { [void]$sb.Append('\"') }
        elseif ($code -eq 92) { [void]$sb.Append('\\') }
        elseif ($code -eq 8)  { [void]$sb.Append('\b') }
        elseif ($code -eq 12) { [void]$sb.Append('\f') }
        elseif ($code -eq 10) { [void]$sb.Append('\n') }
        elseif ($code -eq 13) { [void]$sb.Append('\r') }
        elseif ($code -eq 9)  { [void]$sb.Append('\t') }
        elseif ($code -lt 32) { [void]$sb.AppendFormat('\u{0:x4}', $code) }
        elseif ($code -ge 0xD800 -and $code -le 0xDBFF) {
            if (($i + 1) -lt $len) {
                $next = [int][char]$s[$i + 1]
                if ($next -ge 0xDC00 -and $next -le 0xDFFF) {
                    [void]$sb.Append($ch)
                    [void]$sb.Append($s[$i + 1])
                    $i++
                    continue
                }
            }
            [void]$sb.Append('\ufffd')
        }
        elseif ($code -ge 0xDC00 -and $code -le 0xDFFF) {
            [void]$sb.Append('\ufffd')
        }
        else { [void]$sb.Append($ch) }
    }
    [void]$sb.Append('"')
    return $sb.ToString()
}

function New-JsonObj {
    return , (New-Object System.Collections.Generic.List[string])
}
function Add-JsonRaw($list, [string]$k, [string]$raw) {
    $list.Add((Escape-Json $k) + ':' + $raw)
}
function Add-JsonStr($list, [string]$k, [string]$v) {
    if ($null -ne $v -and $v.Length -gt 0) {
        $list.Add((Escape-Json $k) + ':' + (Escape-Json $v))
    }
}
function Add-JsonNum($list, [string]$k, $v) {
    if ($null -ne $v) {
        $list.Add((Escape-Json $k) + ':' + ([Convert]::ToString($v, [Globalization.CultureInfo]::InvariantCulture)))
    }
}
function Add-JsonBool($list, [string]$k, [bool]$v) {
    $list.Add((Escape-Json $k) + ':' + $(if ($v) { 'true' } else { 'false' }))
}
function To-JsonObj($list) {
    return '{' + ($list -join ',') + '}'
}
function To-JsonStrArray($items) {
    $parts = New-Object System.Collections.Generic.List[string]
    foreach ($it in $items) { $parts.Add((Escape-Json ([string]$it))) }
    return '[' + ($parts -join ',') + ']'
}

$isWinPath = ([System.IO.Path]::DirectorySeparatorChar -eq '\')
function Join-Sub([string]$base, [string]$rel) {
    if (-not $base) { return '' }
    $r = if ($isWinPath) { $rel.Replace('/', '\') } else { $rel.Replace('\', '/') }
    return [System.IO.Path]::Combine($base, $r)
}

# --- Read-only File / Hash / PE / Log Helpers ---
function Open-ReadShared([string]$path) {
    return New-Object System.IO.FileStream($path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, ([System.IO.FileShare]::ReadWrite -bor [System.IO.FileShare]::Delete))
}

function Read-TextShared([string]$path, [int]$maxBytes) {
    $fs = $null
    try {
        $fs = Open-ReadShared $path
        $len = $fs.Length
        if ($maxBytes -gt 0 -and $len -gt $maxBytes) {
            [void]$fs.Seek($len - $maxBytes, [System.IO.SeekOrigin]::Begin)
            $toRead = $maxBytes
        } else {
            $toRead = [int]$len
        }
        $buf = New-Object byte[] $toRead
        $off = 0
        while ($off -lt $toRead) {
            $n = $fs.Read($buf, $off, $toRead - $off)
            if ($n -le 0) { break }
            $off += $n
        }
        return $utf8NoBom.GetString($buf, 0, $off)
    } catch {
        return $null
    } finally {
        if ($fs) { try { $fs.Dispose() } catch {} }
    }
}

function Get-Sha256Hex([string]$path) {
    $fs = $null
    $sha = $null
    try {
        $fs = Open-ReadShared $path
        try { $sha = [System.Security.Cryptography.SHA256]::Create() }
        catch { $sha = New-Object System.Security.Cryptography.SHA256Managed }
        $hash = $sha.ComputeHash($fs)
        return ([BitConverter]::ToString($hash).Replace('-', '').ToLowerInvariant())
    } catch {
        return ''
    } finally {
        if ($sha) { try { $sha.Dispose() } catch {} }
        if ($fs)  { try { $fs.Dispose() } catch {} }
    }
}

function Get-FileVersionStr([string]$path) {
    try {
        if (-not (Test-Path -LiteralPath $path)) { return $null }
        $vi = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($path)
        $fv = if ($vi.FileVersion) { $vi.FileVersion.Trim() } else { '' }
        $pv = if ($vi.ProductVersion) { $vi.ProductVersion.Trim() } else { '' }
        $co = if ($vi.CompanyName) { $vi.CompanyName.Trim() } else { '' }
        $fd = if ($vi.FileDescription) { $vi.FileDescription.Trim() } else { '' }
        return @{
            FileVersion = $fv
            ProductVersion = $pv
            CompanyName = $co
            FileDescription = $fd
        }
    } catch {
        return $null
    }
}

function Test-ZoneIdentifier([string]$path) {
    try {
        # HostUrl and ReferrerUrl may contain signed download credentials.
        foreach ($line in (Get-Content -LiteralPath $path -Stream 'Zone.Identifier' -ErrorAction Stop)) {
            if ($line -match '^\s*ZoneId\s*=\s*([0-4])\s*\x00?$') { return $Matches[1] }
        }
    } catch {}
    return ''
}

function Get-AuthSigStatus([string]$path) {
    try {
        if (Get-Command Get-AuthenticodeSignature -ErrorAction SilentlyContinue) {
            $sig = Get-AuthenticodeSignature -LiteralPath $path -ErrorAction Stop
            if ($sig) {
                $subj = ''
                if ($sig.SignerCertificate -and $sig.SignerCertificate.Subject) {
                    $subj = $sig.SignerCertificate.Subject
                }
                return ($sig.Status.ToString() + $(if ($subj) { " ($subj)" } else { '' }))
            }
        }
    } catch {}
    return 'unavailable'
}

function Read-PeInfo([string]$path, [bool]$scanStarveJit) {
    $info = @{
        Exists = $false
        Size = [int64]0
        MtimeUtc = ''
        Sha256 = ''
        ValidPe = $false
        Machine = ''
        MachineRaw = [uint32]0
        PeType = ''
        TimeDateStamp = [uint32]0
        SizeOfImage = [uint32]0
        EntryPoint = [uint32]0
        Characteristics = [uint32]0
        FileVersion = ''
        ProductVersion = ''
        CompanyName = ''
        ZoneId = ''
        AuthSig = ''
        HasStarveJitMarker = $false
        EmbeddedStarveJitVer = ''
        EmbeddedDstTargets = ''
        MinGWRuntime = ''
        Error = ''
        MtimeUtcDt = $null
        CtimeUtcDt = $null
    }
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return $info }
    $info.Exists = $true
    try {
        $fi = Get-Item -LiteralPath $path -ErrorAction Stop
        $info.Size = [int64]$fi.Length
        $info.MtimeUtc = $fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')
        $info.MtimeUtcDt = $fi.LastWriteTimeUtc
        $info.CtimeUtcDt = $fi.CreationTimeUtc
    } catch { $info.Error = $_.Exception.Message }

    $info.Sha256 = Get-Sha256Hex $path
    $vi = Get-FileVersionStr $path
    if ($vi) {
        $info.FileVersion = $vi.FileVersion
        $info.ProductVersion = $vi.ProductVersion
        $info.CompanyName = $vi.CompanyName
    }
    $info.ZoneId = Test-ZoneIdentifier $path

    $fs = $null
    try {
        $fs = Open-ReadShared $path
        if ($fs.Length -ge 64) {
            $dos = New-Object byte[] 64
            [void]$fs.Read($dos, 0, 64)
            if ($dos[0] -eq 0x4D -and $dos[1] -eq 0x5A) {
                $lfanew = [BitConverter]::ToInt32($dos, 0x3C)
                if ($lfanew -gt 0 -and ($lfanew + 24 + 96) -le $fs.Length) {
                    [void]$fs.Seek($lfanew, [System.IO.SeekOrigin]::Begin)
                    $hdr = New-Object byte[] 120
                    $rd = $fs.Read($hdr, 0, 120)
                    if ($rd -ge 104 -and $hdr[0] -eq 0x50 -and $hdr[1] -eq 0x45 -and $hdr[2] -eq 0 -and $hdr[3] -eq 0) {
                        $info.ValidPe = $true
                        $mach = [BitConverter]::ToUInt16($hdr, 4)
                        $info.MachineRaw = [uint32]$mach
                        if ($mach -eq 0x8664) { $info.Machine = 'AMD64 (0x8664)' }
                        elseif ($mach -eq 0x014c) { $info.Machine = 'i386 (0x014c)' }
                        elseif ($mach -eq 0xAA64) { $info.Machine = 'ARM64 (0xaa64)' }
                        else { $info.Machine = ('0x{0:x4}' -f $mach) }
                        $info.TimeDateStamp   = [BitConverter]::ToUInt32($hdr, 8)
                        $info.Characteristics = [uint32]([BitConverter]::ToUInt16($hdr, 22))
                        $optMagic = [BitConverter]::ToUInt16($hdr, 24)
                        if ($optMagic -eq 0x20b) { $info.PeType = 'PE32+' }
                        elseif ($optMagic -eq 0x10b) { $info.PeType = 'PE32' }
                        else { $info.PeType = ('0x{0:x}' -f $optMagic) }
                        $info.EntryPoint  = [BitConverter]::ToUInt32($hdr, 24 + 16)
                        $info.SizeOfImage = [BitConverter]::ToUInt32($hdr, 24 + 56)
                    }
                }
            }
        }
        if ($scanStarveJit -and $fs.Length -gt 0) {
            $maxScan = [int][Math]::Min($fs.Length, [int64](12 * 1024 * 1024))
            [void]$fs.Seek(0, [System.IO.SeekOrigin]::Begin)
            $raw = New-Object byte[] $maxScan
            $got = 0
            while ($got -lt $maxScan) {
                $n = $fs.Read($raw, $got, $maxScan - $got)
                if ($n -le 0) { break }
                $got += $n
            }
            $ascii = [Text.Encoding]::ASCII.GetString($raw, 0, $got)
            if ($ascii.IndexOf('StarveJIT') -ge 0) {
                $info.HasStarveJitMarker = $true
                # DLL name in the import strings of dynamically linked MinGW builds.
                $rt = [regex]::Match($ascii, '(?i)\x00(lib(?:winpthread-1|gcc_s_seh-1|stdc\+\+-6|ssp-0|gomp-1)\.dll)\x00')
                if ($rt.Success) { $info.MinGWRuntime = $rt.Groups[1].Value }
                $mv = [regex]::Match($ascii, 'StarveJIT ([0-9]+\.[0-9]+\.[0-9a-zA-Z._-]+)')
                if ($mv.Success) { $info.EmbeddedStarveJitVer = $mv.Groups[1].Value }
                $targets = New-Object System.Collections.Generic.List[string]
                foreach ($mt in [regex]::Matches($ascii, 'DST (?:Client|Dedicated Server) x64 \(build [0-9]+\)')) {
                    if (-not $targets.Contains($mt.Value)) { $targets.Add($mt.Value) }
                }
                if ($targets.Count -gt 0) { $info.EmbeddedDstTargets = ($targets -join '; ') }
            }
        }
    } catch {
        $info.Error = $_.Exception.Message
    } finally {
        if ($fs) { try { $fs.Dispose() } catch {} }
    }
    return $info
}

# Repeat-folding log reader (matches FoldedLog contract: first 80 lines + up to maxTailBytes folded tail)
function Get-FoldedLog([string]$path, [int]$startupCap, [int]$maxTailBytes, $metadata = $null) {
    if (-not $path -or -not (Test-Path -LiteralPath $path)) { return '' }
    $fs = $null
    $sr = $null
    try {
        $fs = Open-ReadShared $path
        # Cap raw scan to last 4 MB if huge, preserving first 32 KB startup header when file > 4 MB
        $rawHead = ''
        $rawTail = ''
        if ($fs.Length -gt (4 * 1024 * 1024)) {
            $hBuf = New-Object byte[] (32 * 1024)
            $hn = $fs.Read($hBuf, 0, $hBuf.Length)
            $rawHead = $utf8NoBom.GetString($hBuf, 0, $hn)
            [void]$fs.Seek($fs.Length - (2 * 1024 * 1024), [System.IO.SeekOrigin]::Begin)
            $tBuf = New-Object byte[] (2 * 1024 * 1024)
            $tn = 0
            while ($tn -lt $tBuf.Length) {
                $r = $fs.Read($tBuf, $tn, $tBuf.Length - $tn)
                if ($r -le 0) { break }
                $tn += $r
            }
            $rawTail = $utf8NoBom.GetString($tBuf, 0, $tn)
            $nl = $rawTail.IndexOf("`n")
            if ($nl -ge 0) { $rawTail = $rawTail.Substring($nl + 1) }
            $allLines = @($rawHead -split "`r?`n") + @('--- [ middle of >4MB log skipped ] ---') + @($rawTail -split "`r?`n")
        } else {
            $sr = New-Object System.IO.StreamReader($fs, $utf8NoBom)
            $text = $sr.ReadToEnd()
            $allLines = $text -split "`r?`n"
        }

        $stampRe = New-Object System.Text.RegularExpressions.Regex('^\[([0-9]{2,4}:[0-9]{2}:[0-9]{2})\]: ?')
        $folded = New-Object System.Collections.Generic.List[object]
        foreach ($ln in $allLines) {
            $st = ''
            $body = $ln
            $m = $stampRe.Match($ln)
            if ($m.Success) {
                $st = $m.Groups[1].Value
                $body = $ln.Substring($m.Length)
            }
            if ($body.Length -gt 8192) { $body = $body.Substring(0, 8192) + '...[truncated]' }
            $body = $body -replace '\b(?:[KO]U_[\w-]+|7656119\d{10})\b', '[redacted]'
            $body = $body -replace '^(Command Line Arguments|Logging in as|using inventory state token|\[(?:Say|Whisper|Chat)\]).*$', '$1 [redacted]'
            # Preserve startup metadata before trimming the middle of the attachment.
            if ($null -ne $metadata -and $body -match '^(?:Version:|Steam AppBuildID:|Loading mod:|\[StarveJIT\] Active:)') {
                $metadata.Add($body)
            }
            $fc = $folded.Count
            if ($fc -gt 0 -and $folded[$fc - 1].Body -eq $body) {
                $folded[$fc - 1].Count++
                if ($st) { $folded[$fc - 1].Last = $st }
                continue
            }
            # 2-line and 3-line cycle folding
            if ($fc -ge 3 -and $folded[$fc - 3].Body -eq $folded[$fc - 1].Body -and $folded[$fc - 2].Body -eq $body) {
                $folded[$fc - 3].Count += $folded[$fc - 1].Count
                if ($folded[$fc - 1].Last) { $folded[$fc - 3].Last = $folded[$fc - 1].Last }
                $folded[$fc - 2].Count++
                if ($st) { $folded[$fc - 2].Last = $st }
                $folded.RemoveAt($fc - 1)
                continue
            }
            if ($fc -ge 5 -and $folded[$fc - 5].Body -eq $folded[$fc - 2].Body -and $folded[$fc - 4].Body -eq $folded[$fc - 1].Body -and $folded[$fc - 3].Body -eq $body) {
                $folded[$fc - 5].Count += $folded[$fc - 2].Count
                if ($folded[$fc - 2].Last) { $folded[$fc - 5].Last = $folded[$fc - 2].Last }
                $folded[$fc - 4].Count += $folded[$fc - 1].Count
                if ($folded[$fc - 1].Last) { $folded[$fc - 4].Last = $folded[$fc - 1].Last }
                $folded[$fc - 3].Count++
                if ($st) { $folded[$fc - 3].Last = $st }
                $folded.RemoveAt($fc - 1)
                $folded.RemoveAt($fc - 2)
                continue
            }
            $entry = New-Object PSObject -Property @{ First = $st; Last = $st; Body = $body; Count = 1 }
            $folded.Add($entry)
        }

        function Format-FoldEntry($e) {
            $s = $(if ($e.First) { '[' + $e.First + ']: ' } else { '' }) + $e.Body
            if ($e.Count -gt 1) {
                $s += '  [x' + $e.Count
                if ($e.Last -and $e.Last -ne $e.First) { $s += ', last ' + $e.Last }
                $s += ']'
            }
            return $s
        }

        $headSb = New-Object System.Text.StringBuilder
        $headEnd = [Math]::Min($startupCap, $folded.Count)
        for ($i = 0; $i -lt $headEnd; $i++) {
            [void]$headSb.Append((Format-FoldEntry $folded[$i]) + "`n")
        }
        if ($folded.Count -le $startupCap) {
            $res = $headSb.ToString()
            if ($res.Length -gt $maxTailBytes) { return $res.Substring($res.Length - $maxTailBytes) }
            return $res
        }

        $tailLines = New-Object System.Collections.Generic.List[string]
        $tailBytes = 0
        $omitted = 0
        for ($i = $folded.Count - 1; $i -ge $headEnd; $i--) {
            $fmt = (Format-FoldEntry $folded[$i]) + "`n"
            $b = $utf8NoBom.GetByteCount($fmt)
            if (($tailBytes + $b) -le $maxTailBytes -or $tailLines.Count -eq 0) {
                $tailLines.Add($fmt)
                $tailBytes += $b
            } else {
                $omitted += $folded[$i].Count
            }
        }
        $tailLines.Reverse()
        $outSb = New-Object System.Text.StringBuilder
        [void]$outSb.Append($headSb.ToString())
        if ($omitted -gt 0) {
            [void]$outSb.Append("`n--- [ $omitted intermediate log lines omitted ] ---`n`n")
        }
        foreach ($tl in $tailLines) { [void]$outSb.Append($tl) }
        return $outSb.ToString()
    } catch {
        return ''
    } finally {
        if ($sr) { try { $sr.Dispose() } catch {} }
        if ($fs) { try { $fs.Dispose() } catch {} }
    }
}

# ========================================================================
# 1. OS, Runtime, Hardware, Wine/Proton & System DLL Versions
# ========================================================================
$issues = New-Object System.Collections.Generic.List[string]
$issueDetails = New-Object System.Collections.Generic.List[string]
$consoleIssues = New-Object System.Collections.Generic.List[string]
function Add-Issue([string]$code, [string]$en, [string]$zh) {
    if (-not $issues.Contains($code)) {
        $issues.Add($code)
        $issueDetails.Add("[$code] $en | $zh")
        # A download zone alone is not evidence of a failed launch.
        if ($code -ne 'DBGHELP_MOTW_PRESENT') {
            $consoleIssues.Add((Get-DiagText $zh $en))
        }
    }
}

$cv = $null
try { $cv = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction Stop } catch {}
$osProduct  = if ($cv -and $cv.ProductName) { [string]$cv.ProductName } else { [Environment]::OSVersion.VersionString }
$osDisplay  = if ($cv -and $cv.DisplayVersion) { [string]$cv.DisplayVersion } elseif ($cv -and $cv.ReleaseId) { [string]$cv.ReleaseId } else { '' }
$osRelease  = if ($cv -and $cv.ReleaseId) { [string]$cv.ReleaseId } else { '' }
$osBuild    = if ($cv -and $cv.CurrentBuild) { [string]$cv.CurrentBuild } else { [string][Environment]::OSVersion.Version.Build }
$osUbr      = if ($cv -and $null -ne $cv.UBR) { [string]$cv.UBR } else { '' }
$osMaj      = if ($cv -and $null -ne $cv.CurrentMajorVersionNumber) { [int]$cv.CurrentMajorVersionNumber } else { [Environment]::OSVersion.Version.Major }
$osMin      = if ($cv -and $null -ne $cv.CurrentMinorVersionNumber) { [int]$cv.CurrentMinorVersionNumber } else { [Environment]::OSVersion.Version.Minor }
$osEdition  = if ($cv -and $cv.EditionID) { [string]$cv.EditionID } else { '' }
$osArch     = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } elseif ($env:PROCESSOR_ARCHITECTURE) { $env:PROCESSOR_ARCHITECTURE } else { 'unknown' }
$procArch   = if ($env:PROCESSOR_ARCHITECTURE) { $env:PROCESSOR_ARCHITECTURE } else { 'unknown' }
$osVerStr   = if ($cv -and $null -ne $cv.CurrentMajorVersionNumber) { "$osMaj.$osMin" } elseif ($cv -and $cv.CurrentVersion) { [string]$cv.CurrentVersion } else { "$osMaj.$osMin" }
$osBuildFull = if ($osUbr) { "$osBuild.$osUbr" } else { $osBuild }
if ($isWinPath -and [int]$osMaj -lt 10 -and [int]$osMaj -gt 0) {
    Add-Issue 'OLD_WINDOWS_OS' "Windows $osVerStr (build $osBuildFull) detected; Win7/8 may lack TLS 1.2 or modern UCRT." "检测到旧版 Windows ($osVerStr, build $osBuildFull)，Win7/8 可能缺少 TLS 1.2 或 UCRT 运行库。"
}

# Wine / Proton detection (avoid Add-Type/csc.exe on native Windows to prevent AV false positives)
$wineVer = ''
$isWineEnv = $false
try {
    if ((Test-Path 'HKLM:\Software\Wine') -or (Test-Path 'HKCU:\Software\Wine')) { $isWineEnv = $true }
    $wineReg = Get-ItemProperty -Path 'HKLM:\Software\Wine' -ErrorAction Stop
    if ($wineReg -and $wineReg.Version) { $wineVer = [string]$wineReg.Version }
} catch {}
if ($isWineEnv -and (-not $wineVer)) {
    try {
        Add-Type -MemberDefinition '[DllImport("ntdll.dll", CallingConvention=CallingConvention.Cdecl)] public static extern IntPtr wine_get_version();' -Name 'SjNtdllProbe' -Namespace 'StarveJITDiag' -ErrorAction Stop | Out-Null
        $ptr = [StarveJITDiag.SjNtdllProbe]::wine_get_version()
        if ($ptr -ne [IntPtr]::Zero) {
            $wv = [System.Runtime.InteropServices.Marshal]::PtrToStringAnsi($ptr)
            if ($wv) { $wineVer = $wv }
        }
    } catch {}
    if (-not $wineVer) { $wineVer = 'detected-via-registry' }
}
$platformTag = if ($wineVer) { 'proton' } else { 'windows' }

$psVer = if ($PSVersionTable -and $PSVersionTable.PSVersion) { $PSVersionTable.PSVersion.ToString() } else { 'unknown' }
$clrVer = [Environment]::Version.ToString()
$dotnetVer = ''
$dotnetRelease = ''
try {
    $ndp = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full' -ErrorAction Stop
    if ($ndp) {
        if ($ndp.Version) { $dotnetVer = [string]$ndp.Version }
        if ($null -ne $ndp.Release) {
            $r = [int]$ndp.Release
            $dotnetRelease = [string]$r
            if     ($r -ge 533320) { $dotnetVer = "4.8.1 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 528040) { $dotnetVer = "4.8 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 461808) { $dotnetVer = "4.7.2 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 461308) { $dotnetVer = "4.7.1 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 460798) { $dotnetVer = "4.7 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 394802) { $dotnetVer = "4.6.2 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 394254) { $dotnetVer = "4.6.1 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 393295) { $dotnetVer = "4.6 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 379893) { $dotnetVer = "4.5.2 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 378675) { $dotnetVer = "4.5.1 ($dotnetVer, Release=$r)" }
            elseif ($r -ge 378389) { $dotnetVer = "4.5 ($dotnetVer, Release=$r)" }
        }
    }
} catch {}
if (-not $dotnetVer) { $dotnetVer = "CLR $clrVer" }

$curlVer = ''
try {
    $curlCmd = Get-Command 'curl.exe' -ErrorAction Stop
    if ($curlCmd) {
        $cvOut = & $curlCmd.Path --version 2>$null
        if ($cvOut) { $curlVer = (@($cvOut)[0]).Trim() }
    }
} catch {}

$execPol = ''
try {
    $polList = Get-ExecutionPolicy -List -ErrorAction Stop | ForEach-Object { "$($_.Scope)=$($_.ExecutionPolicy)" }
    $execPol = ($polList -join ', ')
} catch {
    try { $execPol = [string](Get-ExecutionPolicy) } catch {}
}

$isAdmin = $false
try {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $pr = New-Object Security.Principal.WindowsPrincipal($id)
    $isAdmin = $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
} catch {}

$uiCulture = ''
$sysCulture = ''
$codepage = ''
try { $uiCulture = [Globalization.CultureInfo]::CurrentUICulture.Name } catch {}
try { $sysCulture = [Globalization.CultureInfo]::CurrentCulture.Name } catch {}
try { $codepage = [string][Console]::OutputEncoding.CodePage } catch {}

# CPU, RAM, GPU
$cpuModel = ''
try { $cpuModel = (Get-ItemProperty -Path 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0' -ErrorAction Stop).ProcessorNameString.Trim() } catch {}
$cpuCores = [Environment]::ProcessorCount
$ramTotal = [uint64]0
$ramAvail = [uint64]0
$gpus = New-Object System.Collections.Generic.List[object]
try {
    $cs = Get-WmiObject -Class Win32_ComputerSystem -ErrorAction Stop
    if ($cs -and $cs.TotalPhysicalMemory) { $ramTotal = [uint64]$cs.TotalPhysicalMemory }
    $osWmi = Get-WmiObject -Class Win32_OperatingSystem -ErrorAction Stop
    # The registry ProductName can still say Windows 10 on Windows 11.
    if ($osWmi -and $osWmi.Caption) { $osProduct = $osWmi.Caption.Trim() }
    if ($osWmi -and $osWmi.FreePhysicalMemory) { $ramAvail = [uint64]$osWmi.FreePhysicalMemory * 1024 }
    $vcs = Get-WmiObject -Class Win32_VideoController -ErrorAction Stop
    foreach ($vc in @($vcs)) {
        if ($vc -and $vc.Name) {
            $gpus.Add(@{
                Name = [string]$vc.Name
                DriverVersion = if ($vc.DriverVersion) { [string]$vc.DriverVersion } else { '' }
                DriverDate = if ($vc.DriverDate) { ([string]$vc.DriverDate).Substring(0, [Math]::Min(8, ([string]$vc.DriverDate).Length)) } else { '' }
                Status = if ($vc.Status) { [string]$vc.Status } else { '' }
            })
        }
    }
} catch {}
$primaryGpuName = if ($gpus.Count -gt 0) { $gpus[0].Name } else { '' }
$primaryGpuDriver = if ($gpus.Count -gt 0) { $gpus[0].DriverVersion } else { '' }

# Key System32 DLLs
$sys32 = if ($env:SystemRoot) { Join-Sub $env:SystemRoot 'System32' } else { '' }
$sysDllNames = @('dbghelp.dll', 'ucrtbase.dll', 'vcruntime140.dll', 'msvcp140.dll', 'xinput1_3.dll', 'd3dcompiler_43.dll', 'kernel32.dll', 'ntdll.dll')
$sysDllReport = New-Object System.Collections.Generic.List[string]
$sysDllVersions = @{}
$sys32DbghelpPe = $null
if ($sys32) {
    foreach ($dll in $sysDllNames) {
        $dp = Join-Sub $sys32 $dll
        if ($dll -eq 'dbghelp.dll') {
            $sys32DbghelpPe = Read-PeInfo $dp $true
            $ver = if ($sys32DbghelpPe.FileVersion) { $sys32DbghelpPe.FileVersion } else { 'none' }
            $sysDllVersions[$dll] = $ver
            $sysDllReport.Add("  $dll : exists=$($sys32DbghelpPe.Exists), ver=$ver, size=$($sys32DbghelpPe.Size), pe=$($sys32DbghelpPe.Machine), starvejit_marker=$($sys32DbghelpPe.HasStarveJitMarker)")
            if (-not $sys32DbghelpPe.Exists -or -not $sys32DbghelpPe.ValidPe -or $sys32DbghelpPe.HasStarveJitMarker) {
                Add-Issue 'SYSTEM32_DBGHELP_MISSING_OR_PROXY' "System32\dbghelp.dll is missing, invalid, or overwritten with StarveJIT proxy!" "System32\dbghelp.dll 缺失、损坏或被误替换为 StarveJIT 代理（会导致无限递归闪退）！"
            }
        } else {
            if (Test-Path -LiteralPath $dp) {
                $vi = Get-FileVersionStr $dp
                $fi = Get-Item -LiteralPath $dp -ErrorAction SilentlyContinue
                $ver = if ($vi -and $vi.FileVersion) { $vi.FileVersion } else { 'none' }
                $sysDllVersions[$dll] = $ver
                $sysDllReport.Add("  $dll : exists=True, ver=$ver, size=$(if($fi){$fi.Length}else{0})")
            } else {
                $sysDllVersions[$dll] = 'missing'
                $sysDllReport.Add("  $dll : exists=False")
            }
        }
    }
}

# Running security / overlay / launcher / DST processes
$watchedProcs = @{
    'MsMpEng' = 'Windows Defender'; 'MpDefenderCoreService' = 'Windows Defender';
    '360Tray' = '360 Safe'; '360Safe' = '360 Safe'; 'ZhuDongFangYu' = '360 Safe'; '360sd' = '360 Antivirus';
    'HipsDaemon' = 'Huorong (火绒)'; 'HipsTray' = 'Huorong (火绒)'; 'wsctrlsvc' = 'Huorong (火绒)';
    'QQPCTray' = 'Tencent PC Manager (电脑管家)'; 'QQPCRTP' = 'Tencent PC Manager (电脑管家)';
    'kxetray' = 'Kingsoft Antivirus (金山毒霸)'; 'avp' = 'Kaspersky'; 'avpui' = 'Kaspersky';
    'McShield' = 'McAfee'; 'AvastSvc' = 'Avast'; 'AVGSvc' = 'AVG'; 'ekrn' = 'ESET'; 'bdagent' = 'Bitdefender';
    'steam' = 'Steam'; 'steamwebhelper' = 'Steam'; 'wegame' = 'WeGame'; 'tgp_daemon' = 'WeGame/TGP'; 'rail' = 'WeGame/Rail';
    'Overwolf' = 'Overwolf'; 'RTSS' = 'RivaTuner (RTSS)'; 'MSIAfterburner' = 'MSI Afterburner';
    'GamePP' = 'GamePP (游戏加加)'; 'Discord' = 'Discord'; 'nvcontainer' = 'NVIDIA Overlay';
    'uu' = 'UU Booster'; 'leigod' = 'Leigod Booster';
    'dontstarve_steam_x64' = 'DST Client x64'; 'dontstarve_steam' = 'DST Client x86';
    'dontstarve_dedicated_server_nullrenderer_x64' = 'DST Server x64'; 'StarveJITReporter' = 'StarveJIT Reporter'
}
$foundProcs = New-Object System.Collections.Generic.List[string]
$avLabels = New-Object System.Collections.Generic.List[string]
$dstRunning = $false
try {
    $allProcs = Get-Process -ErrorAction Stop
    $seenP = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($p in $allProcs) {
        $pn = $p.ProcessName
        if ($watchedProcs.ContainsKey($pn)) {
            $lbl = $watchedProcs[$pn]
            if ($seenP.Add($pn)) {
                $pPath = ''
                try { if ($p.Path) { $pPath = " [$($p.Path)]" } } catch {}
                $foundProcs.Add("  $pn ($lbl)$pPath")
            }
            if ($pn -match '^(MsMpEng|MpDefender|360|ZhuDong|Hips|wsctrl|QQPC|kxe|avp|McShield|Avast|AVG|ekrn|bdagent)') {
                if (-not $avLabels.Contains($lbl)) { $avLabels.Add($lbl) }
            }
            if ($pn -match '^dontstarve_') { $dstRunning = $true }
        }
    }
} catch {}
if ($dstRunning) {
    Add-Issue 'DST_RUNNING_NOW' 'Don''t Starve Together is currently running (can block install_windows.bat from copying dbghelp.dll).' '检测到《饥荒联机版》正在运行中（可能导致 install_windows.bat 复制 dbghelp.dll 失败）。'
}

# ========================================================================
# 2. Complete DST & Steam / WeGame Path Discovery Trace
# ========================================================================
$trace = New-Object System.Collections.Generic.List[string]
$dstDirs = New-Object System.Collections.Generic.List[string]
$seenDst = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
$only32Dirs = New-Object System.Collections.Generic.List[string]
$wegameDirs = New-Object System.Collections.Generic.List[string]

function Check-DstCandidate([string]$raw, [string]$source) {
    if (-not $raw) { return }
    $d = $raw.Trim().Trim('"')
    if ($isWinPath) { $d = $d.Replace('/', '\').TrimEnd('\') } else { $d = $d.TrimEnd('/') }
    if (-not $d) { return }
    if (-not (Test-Path -LiteralPath $d)) {
        $trace.Add("  [miss] ($source) $d")
        return
    }
    if ((Test-Path -LiteralPath (Join-Sub $d 'dontstarve_steam_x64.exe')) -or
        (Test-Path -LiteralPath (Join-Sub $d 'dontstarve_dedicated_server_nullrenderer_x64.exe'))) {
        $d = Split-Path -Parent $d
    }
    $has64 = (Test-Path -LiteralPath (Join-Sub $d 'bin64\dontstarve_steam_x64.exe')) -or
             (Test-Path -LiteralPath (Join-Sub $d 'bin64\dontstarve_dedicated_server_nullrenderer_x64.exe'))
    $has32 = (Test-Path -LiteralPath (Join-Sub $d 'bin\dontstarve_steam.exe')) -or
             (Test-Path -LiteralPath (Join-Sub $d 'bin\dontstarve_rail.exe'))
    $isWg  = ($d -match '(?i)wegame|rail_apps') -or (Test-Path -LiteralPath (Join-Sub $d 'bin\dontstarve_rail.exe')) -or (Test-Path -LiteralPath (Join-Sub $d 'bin64\dontstarve_rail_x64.exe'))
    if ($isWg -and -not $wegameDirs.Contains($d)) { $wegameDirs.Add($d) }
    if ($has64) {
        if ($seenDst.Add($d)) {
            $dstDirs.Add($d)
            $trace.Add("  [HIT64] ($source) $d")
        }
    } elseif ($has32) {
        if (-not $only32Dirs.Contains($d)) { $only32Dirs.Add($d) }
        $trace.Add("  [ONLY32] ($source) $d")
    } elseif ($isWg) {
        $trace.Add("  [WEGAME] ($source) $d")
    } else {
        $trace.Add("  [no-bin] ($source) $d")
    }
}

if ($dstArg) { Check-DstCandidate $dstArg 'cli-arg' }

# Steam Uninstall registry
foreach ($k in @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 322330',
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050',
    'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 343050'
)) {
    try {
        $loc = (Get-ItemProperty -Path $k -ErrorAction Stop).InstallLocation
        if ($loc) { Check-DstCandidate $loc "reg:$k" }
    } catch {}
}

# Steam roots & Steam version
$steamRoots = New-Object System.Collections.Generic.List[string]
$seenRoots = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
function Add-SteamRoot([string]$p, [string]$src) {
    if (-not $p) { return }
    $c = $p.Trim().Trim('"')
    if ($isWinPath) { $c = $c.Replace('/', '\').TrimEnd('\') } else { $c = $c.TrimEnd('/') }
    if ($c -and (Test-Path -LiteralPath $c) -and $seenRoots.Add($c)) {
        $steamRoots.Add($c)
        $trace.Add("  [steam-root] ($src) $c")
    }
}
if ($isWinPath) {
    foreach ($k in @('HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam', 'HKLM:\SOFTWARE\Valve\Steam')) {
        try {
            $p = Get-ItemProperty -Path $k -ErrorAction Stop
            if ($p.SteamPath)   { Add-SteamRoot $p.SteamPath "$k.SteamPath" }
            if ($p.InstallPath) { Add-SteamRoot $p.InstallPath "$k.InstallPath" }
            if ($p.SteamExe)    { Add-SteamRoot (Split-Path -Parent $p.SteamExe) "$k.SteamExe" }
        } catch {}
    }
    try {
        Get-Process -Name steam -ErrorAction SilentlyContinue | ForEach-Object {
            if ($_.Path) { Add-SteamRoot (Split-Path -Parent $_.Path) 'running-steam' }
        }
    } catch {}
    foreach ($drv in [IO.DriveInfo]::GetDrives()) {
        try {
            if ($drv.IsReady -and ($drv.DriveType -eq 'Fixed' -or $drv.DriveType -eq 'Removable')) {
                $r = $drv.RootDirectory.FullName
                foreach ($sub in @('Program Files (x86)\Steam', 'Program Files\Steam', 'Steam', 'SteamLibrary', 'Games\Steam', 'Games\SteamLibrary', 'Game\Steam', 'Game\SteamLibrary')) {
                    Add-SteamRoot (Join-Sub $r $sub) 'drive-scan'
                }
                foreach ($wgSub in @('WeGameApps\rail_apps', 'Program Files (x86)\WeGameApps\rail_apps', 'Games\WeGameApps\rail_apps')) {
                    $wgBase = Join-Sub $r $wgSub
                    if (Test-Path -LiteralPath $wgBase) {
                        Get-ChildItem -LiteralPath $wgBase -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '(?i)starve|2000013' } | ForEach-Object {
                            Check-DstCandidate $_.FullName 'wegame-scan'
                        }
                    }
                }
            }
        } catch {}
    }
}
if ($env:SJ_DIAG_STEAM_ROOT) { Add-SteamRoot $env:SJ_DIAG_STEAM_ROOT 'env-steam-root' }

# WeGame / Rail registry check
foreach ($wk in @('HKCU:\Software\Tencent\WeGame', 'HKLM:\SOFTWARE\WOW6432Node\Tencent\WeGame', 'HKCU:\Software\Tencent\rail')) {
    try {
        $wp = Get-ItemProperty -Path $wk -ErrorAction Stop
        foreach ($prop in @('InstallPath', 'GameInstallPath', 'Path')) {
            if ($wp.$prop) { $trace.Add("  [wegame-reg] $wk.$prop = $($wp.$prop)") }
        }
    } catch {}
}

$steamVersion = ''
$steamManifestInfo = ''
foreach ($sr in $steamRoots) {
    $se = Join-Path $sr 'steam.exe'
    if (-not $steamVersion -and (Test-Path -LiteralPath $se)) {
        $svi = Get-FileVersionStr $se
        if ($svi -and $svi.FileVersion) { $steamVersion = $svi.FileVersion }
        elseif ($svi -and $svi.ProductVersion) { $steamVersion = $svi.ProductVersion }
    }
    $pkg = Join-Sub $sr 'package\steam_client_win32.installed'
    if (-not $steamManifestInfo -and (Test-Path -LiteralPath $pkg)) {
        $pt = Read-TextShared $pkg 4096
        if ($pt) {
            $mv = [regex]::Match($pt, '"version"\s+"([^"]+)"')
            if ($mv.Success) { $steamManifestInfo = $mv.Groups[1].Value }
            else {
                $fi = Get-Item -LiteralPath $pkg -ErrorAction SilentlyContinue
                if ($fi) { $steamManifestInfo = 'installed ' + $fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mmZ') }
            }
        }
    }
}

# Steam libraries + appmanifests
$steamLibs = New-Object System.Collections.Generic.List[string]
$seenLibs = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
function Add-SteamLib([string]$p) {
    if (-not $p) { return }
    $c = $p.Trim().Trim('"')
    if ($isWinPath) { $c = $c.Replace('\\', '\').Replace('/', '\').TrimEnd('\') } else { $c = $c.TrimEnd('/') }
    if ($c -and (Test-Path -LiteralPath $c) -and $seenLibs.Add($c)) {
        $steamLibs.Add($c)
        $trace.Add("  [steam-lib] $c")
    }
}
foreach ($sr in $steamRoots) {
    Add-SteamLib $sr
    foreach ($rel in @('steamapps\libraryfolders.vdf', 'config\libraryfolders.vdf')) {
        $vdf = Join-Sub $sr $rel
        if (Test-Path -LiteralPath $vdf) {
            $txt = Read-TextShared $vdf 262144
            if ($txt) {
                foreach ($m in [regex]::Matches($txt, '"path"\s+"([^"]+)"')) { Add-SteamLib $m.Groups[1].Value }
                foreach ($m in [regex]::Matches($txt, '(?m)^\s*"\d+"\s+"([A-Za-z]:[^"]+)"')) { Add-SteamLib $m.Groups[1].Value }
            }
        }
    }
}

$appManifestBuild = ''
$appManifestInfo = New-Object System.Collections.Generic.List[string]
$dstBuildMap = @{}
function Set-DstBuildId([string]$candPath, [string]$bidStr) {
    if (-not $candPath -or -not ($bidStr -match '^\d+$')) { return }
    $norm = $candPath.Trim().Trim('"')
    if ($isWinPath) { $norm = $norm.Replace('/', '\').TrimEnd('\') } else { $norm = $norm.TrimEnd('/') }
    $key = $norm.ToLowerInvariant()
    $val = [int64]$bidStr
    if (-not $dstBuildMap.ContainsKey($key) -or $val -gt $dstBuildMap[$key]) {
        $dstBuildMap[$key] = $val
    }
}
foreach ($lib in $steamLibs) {
    foreach ($appId in @('322330', '343050')) {
        $acf = Join-Sub $lib ("steamapps\appmanifest_{0}.acf" -f $appId)
        if (Test-Path -LiteralPath $acf) {
            $at = Read-TextShared $acf 65536
            if ($at) {
                $mDir = [regex]::Match($at, '"installdir"\s+"([^"]+)"')
                $mBid = [regex]::Match($at, '"buildid"\s+"([^"]+)"')
                $mSt  = [regex]::Match($at, '"StateFlags"\s+"([^"]+)"')
                $bid  = if ($mBid.Success) { $mBid.Groups[1].Value } else { '' }
                $stf  = if ($mSt.Success)  { $mSt.Groups[1].Value }  else { '' }
                $idir = if ($mDir.Success) { $mDir.Groups[1].Value } else { '' }
                if ($appId -eq '322330' -and ($bid -match '^\d+$')) {
                    if (-not $appManifestBuild -or [int64]$bid -gt [int64]$appManifestBuild) { $appManifestBuild = $bid }
                }
                $appManifestInfo.Add("  appmanifest_$appId ($lib): installdir=$idir, buildid=$bid, StateFlags=$stf")
                if ($idir) {
                    $candDir = Join-Sub $lib (Join-Sub 'steamapps\common' $idir)
                    Set-DstBuildId $candDir $bid
                    Check-DstCandidate $candDir "acf:$appId"
                }
            }
        }
    }
    Check-DstCandidate (Join-Sub $lib "steamapps\common\Don't Starve Together") 'common-client'
    Check-DstCandidate (Join-Sub $lib "steamapps\common\Don't Starve Together Dedicated Server") 'common-server'
}

$dstDir = ''
if ($dstDirs.Count -gt 0) {
    if ($dstArg) {
        $dstDir = $dstDirs[0]
    } else {
        $bestDir = $dstDirs[0]
        $bestIsClient = $false
        $bestBid = [int64]-1
        foreach ($cand in $dstDirs) {
            $ck = $cand.ToLowerInvariant()
            $isCli = Test-Path -LiteralPath (Join-Sub $cand 'bin64\dontstarve_steam_x64.exe')
            $cb = if ($dstBuildMap.ContainsKey($ck)) { $dstBuildMap[$ck] } else { [int64]0 }
            if (($isCli -and -not $bestIsClient) -or ($isCli -eq $bestIsClient -and $cb -gt $bestBid)) {
                $bestIsClient = $isCli
                $bestBid = $cb
                $bestDir = $cand
            }
        }
        $dstDir = $bestDir
        if ($bestBid -gt 0) { $appManifestBuild = [string]$bestBid }
    }
}
$secondaryDstInfo = New-Object System.Collections.Generic.List[string]
if ($dstDirs.Count -gt 1) {
    foreach ($otherDir in $dstDirs) {
        if ($otherDir -ieq $dstDir) { continue }
        $ok = $otherDir.ToLowerInvariant()
        $obid = if ($dstBuildMap.ContainsKey($ok)) { [string]$dstBuildMap[$ok] } else { 'none' }
        $over = ''
        foreach ($vf in @((Join-Sub $otherDir 'version.txt'), (Join-Sub $otherDir 'data\version.txt'))) {
            if (-not $over -and (Test-Path -LiteralPath $vf)) {
                $vt = Read-TextShared $vf 256
                if ($vt) { $over = $vt.Trim() }
            }
        }
        $odbg = Read-PeInfo (Join-Sub $otherDir 'bin64\dbghelp.dll') $true
        $orep = Test-Path -LiteralPath (Join-Sub $otherDir 'bin64\StarveJIT\StarveJITReporter.exe')
        $odbgDesc = if (-not $odbg.Exists) { 'missing' } elseif ($odbg.HasStarveJitMarker) { "starvejit($($odbg.EmbeddedStarveJitVer),size=$($odbg.Size))" } else { "other(size=$($odbg.Size))" }
        $secondaryDstInfo.Add("  $otherDir | buildid=$obid | version.txt=$over | dbghelp=$odbgDesc | reporter_exe=$orep")
    }
}
if (-not $dstDir) {
    if ($only32Dirs.Count -gt 0) {
        Add-Issue 'ONLY_32BIT_DST' "Only 32-bit DST found ($($only32Dirs[0])), missing bin64\." "仅检测到 32 位《饥荒联机版》（$($only32Dirs[0])），缺少 bin64\，StarveJIT 仅支持 64 位版本。"
    } else {
        Add-Issue 'DST_NOT_FOUND' 'Could not locate 64-bit Don''t Starve Together installation.' '未能自动定位 64 位《饥荒联机版》目录（可把游戏目录拖到本脚本图标上重试）。'
    }
}
if ($wegameDirs.Count -gt 0) {
    Add-Issue 'WEGAME_BUILD_DETECTED' "WeGame/Rail DST directory detected ($($wegameDirs[0])); StarveJIT only supports Steam Build 765779 x64." "检测到 WeGame/Rail 版饥荒目录（$($wegameDirs[0])），StarveJIT 仅适配 Steam 64 位版本（Build 765779）。"
}

# ========================================================================
# 3. Inspect DST bin64/, bin/, PE Headers, Version Files, StarveJIT & Mods
# ========================================================================
$dstVersionTxt = ''
$clientPe = $null
$serverPe = $null
$bin32ExePe = $null
$dbghelpPe = $null
$dbghelpBakPe = $null
$bin32DbghelpPe = $null
$buildMatchTag = 'unknown'
$dbghelpStateTag = 'missing'
$bin64Listing = New-Object System.Collections.Generic.List[string]
$thirdPartyProxies = New-Object System.Collections.Generic.List[string]
$reporterDirListing = New-Object System.Collections.Generic.List[string]
$reporterVer = ''
$reporterExeVer = ''
$reporterExeSha = ''
$workshopVerInstalled = ''
$workshopVerSteam = ''

if ($dstDir) {
    foreach ($vf in @((Join-Sub $dstDir 'version.txt'), (Join-Sub $dstDir 'data\version.txt'))) {
        if (-not $dstVersionTxt -and (Test-Path -LiteralPath $vf)) {
            $vt = Read-TextShared $vf 256
            if ($vt) { $dstVersionTxt = $vt.Trim() }
        }
    }

    $bin64 = Join-Path $dstDir 'bin64'
    $bin32 = Join-Path $dstDir 'bin'

    $clientPe     = Read-PeInfo (Join-Path $bin64 'dontstarve_steam_x64.exe') $false
    $serverPe     = Read-PeInfo (Join-Path $bin64 'dontstarve_dedicated_server_nullrenderer_x64.exe') $false
    $dbghelpPe    = Read-PeInfo (Join-Path $bin64 'dbghelp.dll') $true
    $dbghelpBakPe = Read-PeInfo (Join-Path $bin64 'dbghelp.dll.bak') $true
    $bin32ExePe   = Read-PeInfo (Join-Path $bin32 'dontstarve_steam.exe') $false
    $bin32DbghelpPe = Read-PeInfo (Join-Path $bin32 'dbghelp.dll') $true

    if ($clientPe.Exists) {
        $clientPe.AuthSig = Get-AuthSigStatus (Join-Path $bin64 'dontstarve_steam_x64.exe')
        if ($clientPe.ValidPe -and $clientPe.MachineRaw -eq 0x8664 -and
            $clientPe.TimeDateStamp -eq $EXP_CLIENT_TS -and
            $clientPe.SizeOfImage -eq $EXP_CLIENT_SIZE -and
            $clientPe.EntryPoint -eq $EXP_CLIENT_EP) {
            $buildMatchTag = '765779'
        } else {
            $buildMatchTag = 'mismatch'
            Add-Issue 'BUILD_MISMATCH' ("dontstarve_steam_x64.exe PE fingerprint (ts=0x{0:x8}, img=0x{1:x8}, ep=0x{2:x8}) does not match Steam Build 765779." -f $clientPe.TimeDateStamp, $clientPe.SizeOfImage, $clientPe.EntryPoint) ("dontstarve_steam_x64.exe 指纹与 Steam Build 765779 不匹配（可能为测试分支、未更新、旧版本或非 Steam 版本）。")
        }
    }

    if (-not $dbghelpPe.Exists) {
        $dbghelpStateTag = 'missing'
        Add-Issue 'DBGHELP_MISSING' 'bin64\dbghelp.dll is not present (not installed, or quarantined by antivirus).' 'bin64\dbghelp.dll 不存在（可能尚未安装，或已被杀毒软件隔离删除）。'
    } elseif (-not $dbghelpPe.ValidPe -or $dbghelpPe.MachineRaw -ne 0x8664) {
        $dbghelpStateTag = 'bad_pe'
        Add-Issue 'DBGHELP_BAD_PE' "bin64\dbghelp.dll is not a valid 64-bit PE DLL (size=$($dbghelpPe.Size), machine=$($dbghelpPe.Machine))." "bin64\dbghelp.dll 不是有效的 64 位 DLL（文件大小 $($dbghelpPe.Size)，架构 $($dbghelpPe.Machine)，可能下载损坏或放错文件）。"
    } elseif (-not $dbghelpPe.HasStarveJitMarker) {
        $dbghelpStateTag = 'other'
        Add-Issue 'DBGHELP_NOT_STARVEJIT' 'bin64\dbghelp.dll exists but does not contain StarveJIT marker (third-party or vanilla DLL).' 'bin64\dbghelp.dll 存在但不含 StarveJIT 标识（可能是原版或其他工具的 DLL）。'
    } else {
        $dbghelpStateTag = 'starvejit'
        $dbghelpPe.AuthSig = Get-AuthSigStatus (Join-Path $bin64 'dbghelp.dll')
    }

    if ($dbghelpStateTag -eq 'starvejit' -and $dbghelpPe.MinGWRuntime) {
        $runtime = $dbghelpPe.MinGWRuntime
        if (-not [IO.File]::Exists((Join-Path $bin64 $runtime)) -and
            -not ($sys32 -and [IO.File]::Exists((Join-Sub $sys32 $runtime)))) {
            Add-Issue 'DBGHELP_MINGW_RUNTIME' "The proxy references $runtime, absent from bin64 and System32. A missing runtime can prevent startup. Install the fixed standalone build." "当前 StarveJIT 依赖 $runtime，在 bin64 和 System32 均未找到。可能导致点击启动后没有窗口。请安装已静态链接的修复版。"
        }
    }
    if ($clientPe.ValidPe -and $clientPe.MachineRaw -eq 0x8664) {
        foreach ($dll in @('msvcp140.dll','vcruntime140.dll','xinput1_3.dll','d3dcompiler_43.dll')) {
            if ($sysDllVersions[$dll] -ne 'missing' -or [IO.File]::Exists((Join-Path $bin64 $dll))) { continue }
            if ($dll -match '^xinput|^d3dcompiler') {
                Add-Issue 'DST_DIRECTX_RUNTIME' "Missing $dll in bin64 and System32. For graphics or startup errors run DXRedist\DXSETUP.exe from DST." "bin64 和 System32 未找到 $dll。若无法启动或初始化图形，请运行游戏目录下的 DXRedist\DXSETUP.exe。"
            } else {
                Add-Issue 'DST_VC_RUNTIME' "Missing $dll in bin64 and System32. Repair Microsoft Visual C++ v14 Redistributable (x64)." "bin64 和 System32 未找到 $dll。请修复微软 Visual C++ v14 运行库（x64）。"
            }
        }
    }

    if ($dbghelpPe.Exists -and $dbghelpPe.ZoneId -match '^[34]$') {
        Add-Issue 'DBGHELP_MOTW_PRESENT' "bin64\dbghelp.dll has Windows Mark-of-the-Web (ZoneId=$($dbghelpPe.ZoneId)). This alone does not confirm a load failure." "bin64\dbghelp.dll 带有网络下载标记（Zone.Identifier），仅凭此标记无法确认加载失败。"
    }

    if ($bin32DbghelpPe.Exists -and $bin32DbghelpPe.MachineRaw -eq 0x8664) {
        Add-Issue 'DBGHELP_IN_BIN32' "Found dbghelp.dll inside 32-bit bin\ folder (pe=$($bin32DbghelpPe.Machine), starvejit=$($bin32DbghelpPe.HasStarveJitMarker))! This breaks 32-bit DST!" "在 32 位 bin\ 目录中发现了 dbghelp.dll（架构 $($bin32DbghelpPe.Machine)），会导致 32 位饥荒直接闪退！"
    }

    # List bin64/ and check for conflicting third-party proxy DLLs
    $proxyNames = @('d3d11.dll','d3d9.dll','dxgi.dll','opengl32.dll','version.dll','winmm.dll','dinput8.dll','xinput1_3.dll','xinput1_4.dll','dsound.dll','winhttp.dll')
    if (Test-Path -LiteralPath $bin64) {
        Get-ChildItem -LiteralPath $bin64 -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object {
            if ($_.PSIsContainer) {
                $bin64Listing.Add("  [DIR]  $($_.Name)")
            } else {
                $bin64Listing.Add(("  {0,12}  {1}  {2}" -f $_.Length, $_.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ'), $_.Name))
                if ($proxyNames -contains $_.Name.ToLowerInvariant()) {
                    $thirdPartyProxies.Add($_.Name)
                }
            }
        }
    }
    if ($thirdPartyProxies.Count -gt 0) {
        Add-Issue 'THIRD_PARTY_PROXY_DLL' ("Other proxy/overlay DLLs found in bin64\: " + ($thirdPartyProxies -join ', ')) ("在 bin64\ 发现其他代理/外挂 DLL：" + ($thirdPartyProxies -join ', ') + "，可能存在冲突。")
    }

    # bin64\StarveJIT\
    $sjRepDir = Join-Path $bin64 'StarveJIT'
    if (Test-Path -LiteralPath $sjRepDir) {
        Get-ChildItem -LiteralPath $sjRepDir -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object {
            $reporterDirListing.Add(("  {0,12}  {1}  {2}" -f $_.Length, $_.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ'), $_.Name))
        }
        $rvFile = Join-Path $sjRepDir 'reporter.version'
        if (Test-Path -LiteralPath $rvFile) {
            $rv = Read-TextShared $rvFile 128
            if ($rv) { $reporterVer = $rv.Trim() }
        }
        $reFile = Join-Path $sjRepDir 'StarveJITReporter.exe'
        if (Test-Path -LiteralPath $reFile) {
            $rvi = Get-FileVersionStr $reFile
            if ($rvi -and $rvi.FileVersion) { $reporterExeVer = $rvi.FileVersion }
            $reporterExeSha = Get-Sha256Hex $reFile
        }
        $hasAllRep = (Test-Path -LiteralPath $reFile) -and (Test-Path -LiteralPath $rvFile) -and (Test-Path -LiteralPath (Join-Path $sjRepDir 'dsn.txt'))
        if (-not $hasAllRep) {
            Add-Issue 'REPORTER_INCOMPLETE' 'bin64\StarveJIT\ exists but is missing StarveJITReporter.exe, dsn.txt, or reporter.version.' 'bin64\StarveJIT\ 目录不完整（缺少上报组件或配置文件）。'
        }
    }

    # Companion mod in <DST>\mods\workshop-3853257361
    $miLocal = Join-Sub $dstDir 'mods\workshop-3853257361\modinfo.lua'
    if (Test-Path -LiteralPath $miLocal) {
        $mt = Read-TextShared $miLocal 8192
        $mm = [regex]::Match($mt, '(?m)^version\s*=\s*"([^"]+)"')
        if ($mm.Success) { $workshopVerInstalled = $mm.Groups[1].Value }
    }
}

# Companion mod & AV-survival payload check (bin64\dbghelp.dll + StarveJITReporter.exe)
$workshopPayloadReport = New-Object System.Collections.Generic.List[string]
$workshopPayloadDirs = New-Object System.Collections.Generic.List[string]
$seenWsDirs = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
if ($dstDir) {
    $wsLocalDir = Join-Sub $dstDir 'mods\workshop-3853257361'
    if ((Test-Path -LiteralPath (Join-Sub $wsLocalDir 'modinfo.lua')) -and $seenWsDirs.Add($wsLocalDir)) {
        $workshopPayloadDirs.Add($wsLocalDir)
    }
}
foreach ($lib in $steamLibs) {
    $wsSteamDir = Join-Sub $lib 'steamapps\workshop\content\322330\3853257361'
    $miWs = Join-Sub $wsSteamDir 'modinfo.lua'
    if (Test-Path -LiteralPath $miWs) {
        if (-not $workshopVerSteam) {
            $mt = Read-TextShared $miWs 8192
            $mm = [regex]::Match($mt, '(?m)^version\s*=\s*"([^"]+)"')
            if ($mm.Success) { $workshopVerSteam = $mm.Groups[1].Value }
        }
        if ($seenWsDirs.Add($wsSteamDir)) { $workshopPayloadDirs.Add($wsSteamDir) }
    }
}
$workshopPayloadStatus = 'not_found'
$anyWsPayloadOk = $false
foreach ($wsDir in $workshopPayloadDirs) {
    $wsDllPath = Join-Sub $wsDir 'bin64\dbghelp.dll'
    $wsRepPath = Join-Sub $wsDir 'bin64\StarveJIT\StarveJITReporter.exe'
    $wsDllExists = Test-Path -LiteralPath $wsDllPath
    $wsRepExists = Test-Path -LiteralPath $wsRepPath
    $wsDllSize = 0
    if ($wsDllExists) {
        try {
            $fi = Get-Item -LiteralPath $wsDllPath -ErrorAction Stop
            $wsDllSize = [int64]$fi.Length
        } catch {}
    }
    $wsRepSize = 0
    if ($wsRepExists) {
        try {
            $fi = Get-Item -LiteralPath $wsRepPath -ErrorAction Stop
            $wsRepSize = [int64]$fi.Length
        } catch {}
    }
    if ($wsDllExists -and $wsDllSize -gt 0 -and $wsRepExists -and $wsRepSize -gt 0) {
        $anyWsPayloadOk = $true
    }
    $workshopPayloadReport.Add("  $wsDir | dbghelp.dll=$wsDllExists ($wsDllSize B) | StarveJITReporter.exe=$wsRepExists ($wsRepSize B)")
}
if ($workshopPayloadDirs.Count -gt 0) {
    if ($anyWsPayloadOk) {
        $workshopPayloadStatus = 'ok'
    } else {
        $workshopPayloadStatus = 'missing_payload'
        Add-Issue 'WORKSHOP_PAYLOAD_MISSING' 'Workshop mod 3853257361 exists, but its bundled bin64\dbghelp.dll or StarveJITReporter.exe is missing (likely quarantined by antivirus or incomplete Steam download).' '创意工坊模组 3853257361 已下载，但内置的 bin64\dbghelp.dll 或 StarveJITReporter.exe 缺失（可能被杀毒软件隔离或 Steam 下载不完整）。'
    }
}

# ========================================================================
# 4. Steam Launch Options (AppID 322330 ONLY, sanitized), Klei Logs & Mods
# ========================================================================
$launchOptsList = New-Object System.Collections.Generic.List[string]
foreach ($sr in $steamRoots) {
    $ud = Join-Sub $sr 'userdata'
    if (Test-Path -LiteralPath $ud) {
        Get-ChildItem -LiteralPath $ud -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            $lc = Join-Sub $_.FullName 'config\localconfig.vdf'
            if (Test-Path -LiteralPath $lc) {
                $txt = Read-TextShared $lc (2 * 1024 * 1024)
                if ($txt) {
                    $mApp = [regex]::Match($txt, '"322330"\s*\{([^{}]*(?:\{[^{}]*\}[^{}]*)*)\}')
                    if ($mApp.Success) {
                        $mOpt = [regex]::Match($mApp.Groups[1].Value, '"LaunchOptions"\s+"([^"]*)"')
                        if ($mOpt.Success -and $mOpt.Groups[1].Value.Length -gt 0) {
                            $opt = $mOpt.Groups[1].Value
                            $launchOptsList.Add($opt)
                            if ($opt -match '(?i)-32bit|STARVEJIT_DST_DISABLE\s*=\s*1') {
                                Add-Issue 'STEAM_32BIT_LAUNCH_OPTION' "Steam launch options for DST contain -32bit or STARVEJIT_DST_DISABLE=1: $opt" "Steam 启动选项包含 -32bit 或 STARVEJIT_DST_DISABLE=1：$opt"
                            }
                        }
                    }
                }
            }
        }
    }
}

# %LOCALAPPDATA%\StarveJIT\ status
$localSjDir = if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA 'StarveJIT' } else { '' }
$reportingDisabled = ($localSjDir -and (Test-Path -LiteralPath (Join-Path $localSjDir 'reporting.disabled')))
$cachedEnvelopes = New-Object System.Collections.Generic.List[string]
if ($localSjDir -and (Test-Path -LiteralPath $localSjDir)) {
    Get-ChildItem -LiteralPath $localSjDir -Recurse -Filter '*.envelope' -ErrorAction SilentlyContinue | ForEach-Object {
        $cachedEnvelopes.Add("  $($_.FullName.Substring($localSjDir.Length).TrimStart('\')) ($($_.Length) bytes, $($_.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mmZ')))")
    }
}

# Injector log: %TEMP%\starvejit_dst.log (or STARVEJIT_DST_LOG)
$sjLogPath = if ($env:STARVEJIT_DST_LOG) { $env:STARVEJIT_DST_LOG } else { Join-Path ([IO.Path]::GetTempPath()) 'starvejit_dst.log' }
$sjLogText = Get-FoldedLog $sjLogPath 80 (64 * 1024)
$sjLogInfo = if (Test-Path -LiteralPath $sjLogPath) {
    $fi = Get-Item -LiteralPath $sjLogPath -ErrorAction SilentlyContinue
    "exists=True, size=$(if($fi){$fi.Length}else{0}), mtime=$(if($fi){$fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')}else{''})"
} else {
    'exists=False'
}
if ($dbghelpStateTag -eq 'starvejit' -and (-not $sjLogText)) {
    Add-Issue 'STARVEJIT_INJECTOR_NO_LOG' "bin64\dbghelp.dll is installed, but $sjLogPath does not exist or is empty (DLL never loaded, blocked by AV, or crashed before logging)." "bin64\dbghelp.dll 已安装，但未生成 $sjLogPath 日志（可能未以 64 位启动、被杀软拦截，或在 DllMain 阶段即崩溃）。"
}

# Installer log: %TEMP%\starvejit_install.log (or SJ_DIAG_INSTALL_LOG)
$installLogPath = if ($env:SJ_DIAG_INSTALL_LOG) { $env:SJ_DIAG_INSTALL_LOG } else { Join-Path ([IO.Path]::GetTempPath()) 'starvejit_install.log' }
$installLogText = Get-FoldedLog $installLogPath 80 (64 * 1024)
$installLogInfo = if (Test-Path -LiteralPath $installLogPath) {
    $fi = Get-Item -LiteralPath $installLogPath -ErrorAction SilentlyContinue
    "exists=True, size=$(if($fi){$fi.Length}else{0}), mtime=$(if($fi){$fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')}else{''})"
} else {
    'exists=False'
}

# Klei Documents directory
$docsDir = [Environment]::GetFolderPath('MyDocuments')
$kleiDir = if ($env:SJ_DIAG_KLEI_DIR) { $env:SJ_DIAG_KLEI_DIR } elseif ($docsDir) { Join-Sub $docsDir 'Klei\DoNotStarveTogether' } else { '' }
$clientLogPath = if ($kleiDir) { Join-Sub $kleiDir 'client_log.txt' } else { '' }
$clientMetadata = New-Object System.Collections.Generic.List[string]
$clientLogText = Get-FoldedLog $clientLogPath 80 (256 * 1024) $clientMetadata
$clientLogMeta = if ($clientLogPath -and (Test-Path -LiteralPath $clientLogPath)) {
    $fi = Get-Item -LiteralPath $clientLogPath -ErrorAction SilentlyContinue
    "exists=True, size=$(if($fi){$fi.Length}else{0}), mtime=$(if($fi){$fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')}else{''})"
} else { 'exists=False' }

# Parse active engine/companion/build/mods from client_log.txt
$logDstVer = ''
$logSteamBuild = ''
$logSjEngine = ''
$logSjCompanion = ''
$logMods = New-Object System.Collections.Generic.List[string]
$modsMap = @{}
if ($clientMetadata.Count -gt 0) {
    $seenMod = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($ln in $clientMetadata) {
        $m = [regex]::Match($ln, '^(?:\[\d{2,4}:\d{2}:\d{2}\]:\s*)?Version:\s*([0-9]{4,9})\s*$')
        if ($m.Success) { $logDstVer = $m.Groups[1].Value }
        $m = [regex]::Match($ln, 'Steam AppBuildID:\s*([0-9]{1,12})')
        if ($m.Success) { $logSteamBuild = $m.Groups[1].Value }
        $m = [regex]::Match($ln, '\[StarveJIT\] Active: StarveJIT ([0-9.a-zA-Z_-]+).*?companion=([0-9.a-zA-Z_-]+)')
        if ($m.Success) {
            $logSjEngine = $m.Groups[1].Value
            $logSjCompanion = $m.Groups[2].Value
        }
        $m = [regex]::Match($ln, 'Loading mod:\s*(\S+)\s+\((.+)\)\s+Version:(\S*)')
        if ($m.Success -and $logMods.Count -lt 512) {
            $mid = $m.Groups[1].Value
            $mname = $m.Groups[2].Value.Trim()
            $mver = if ($m.Groups[3].Value) { $m.Groups[3].Value.Trim() } else { 'unknown' }
            if ($seenMod.Add($mid)) {
                $logMods.Add("  $mid ($mname) @ $mver")
                $modsMap[$mid] = if ($mname -and $mname -ne $mid) { "$mname @ $mver" } else { $mver }
            }
        }
    }
}

# settings.ini (sanitized: skip token/email/key lines) & recent .dmp / server_log / modoverrides
$settingsSanitized = ''
$dmpFiles = New-Object System.Collections.Generic.List[string]
$serverLogsMeta = New-Object System.Collections.Generic.List[string]
$modOverrideIds = New-Object System.Collections.Generic.List[string]
if ($kleiDir -and (Test-Path -LiteralPath $kleiDir)) {
    $sini = Join-Path $kleiDir 'settings.ini'
    if (Test-Path -LiteralPath $sini) {
        $stxt = Read-TextShared $sini 32768
        if ($stxt) {
            $kept = New-Object System.Collections.Generic.List[string]
            foreach ($ln in ($stxt -split "`r?`n")) {
                if ($ln -match '(?i)token|password|email|ku_|session') { continue }
                $kept.Add('  ' + $ln)
            }
            $settingsSanitized = ($kept -join "`r`n")
        }
    }
    Get-ChildItem -LiteralPath $kleiDir -Filter '*.dmp' -ErrorAction SilentlyContinue | ForEach-Object {
        $dmpFiles.Add("  $($_.Name) ($($_.Length) bytes, $($_.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')))")
    }
    Get-ChildItem -LiteralPath $kleiDir -Directory -ErrorAction SilentlyContinue | ForEach-Object {
        $sub = $_.FullName
        foreach ($shard in @('Master', 'Caves')) {
            $sl = Join-Sub $sub "$shard\server_log.txt"
            if (Test-Path -LiteralPath $sl) {
                $fi = Get-Item -LiteralPath $sl -ErrorAction SilentlyContinue
                if ($fi) { $serverLogsMeta.Add("  $($_.Name)\$shard\server_log.txt ($($fi.Length) bytes, $($fi.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')))") }
            }
            $shDir = Join-Sub $sub $shard
            if (Test-Path -LiteralPath $shDir) {
                Get-ChildItem -LiteralPath $shDir -Filter '*.dmp' -ErrorAction SilentlyContinue | ForEach-Object {
                    $dmpFiles.Add("  $($_.FullName.Substring($kleiDir.Length).TrimStart('\','/')) ($($_.Length) bytes, $($_.LastWriteTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ')))")
                }
            }
        }
        $mo = Join-Sub $sub 'Master\modoverrides.lua'
        if (Test-Path -LiteralPath $mo) {
            $mt = Read-TextShared $mo 65536
            if ($mt) {
                foreach ($mm in [regex]::Matches($mt, '\["(workshop-[0-9]+)"\]\s*=\s*\{[^}]*enabled\s*=\s*true')) {
                    if (-not $modOverrideIds.Contains($mm.Groups[1].Value)) { $modOverrideIds.Add($mm.Groups[1].Value) }
                }
            }
        }
    }
    $cmoLua = Join-Path $kleiDir 'modsettings.lua'
    if (Test-Path -LiteralPath $cmoLua) {
        $mt = Read-TextShared $cmoLua 32768
        if ($mt) {
            foreach ($mm in [regex]::Matches($mt, '(workshop-[0-9]+)')) {
                if (-not $modOverrideIds.Contains($mm.Groups[1].Value)) { $modOverrideIds.Add($mm.Groups[1].Value) }
            }
        }
    }
}

# Resolve modinfo.lua version for enabled modoverrides IDs missing from client_log
foreach ($mid in $modOverrideIds) {
    if ($modsMap.Count -ge 512 -or $modsMap.ContainsKey($mid)) { continue }
    $mver = 'enabled'
    $mname = ''
    $numId = if ($mid -match '^workshop-([0-9]+)$') { $Matches[1] } else { '' }
    $candPaths = New-Object System.Collections.Generic.List[string]
    if ($dstDir) { $candPaths.Add((Join-Sub $dstDir "mods\$mid\modinfo.lua")) }
    if ($numId) {
        foreach ($lib in $steamLibs) {
            $candPaths.Add((Join-Sub $lib "steamapps\workshop\content\322330\$numId\modinfo.lua"))
        }
    }
    foreach ($cp in $candPaths) {
        if (Test-Path -LiteralPath $cp) {
            $mt = Read-TextShared $cp 8192
            if ($mt) {
                $mv = [regex]::Match($mt, '(?m)^version\s*=\s*"([^"]+)"')
                if ($mv.Success) { $mver = $mv.Groups[1].Value }
                $mn = [regex]::Match($mt, '(?m)^name\s*=\s*"([^"]+)"')
                if ($mn.Success) { $mname = $mn.Groups[1].Value }
            }
            break
        }
    }
    $modsMap[$mid] = if ($mname) { "$mname @ $mver" } else { $mver }
}

# ========================================================================
# 5. Windows Application Event Log (1000/1001/1026) & Defender Events
# ========================================================================
$werSb = New-Object System.Text.StringBuilder
$werStaleSb = New-Object System.Text.StringBuilder
$werState = @{ CrashFound = $false; StaleCount = 0; Summary = '' }
$defenderBlockFound = $false
$since = (Get-Date).AddDays(-14)

$dbghelpInstallUtc = $null
if ($dbghelpPe -and $dbghelpPe.Exists) {
    if ($dbghelpPe.CtimeUtcDt -and $dbghelpPe.MtimeUtcDt) {
        $dbghelpInstallUtc = if ($dbghelpPe.CtimeUtcDt -gt $dbghelpPe.MtimeUtcDt) { $dbghelpPe.CtimeUtcDt } else { $dbghelpPe.MtimeUtcDt }
    } elseif ($dbghelpPe.MtimeUtcDt) {
        $dbghelpInstallUtc = $dbghelpPe.MtimeUtcDt
    } elseif ($dbghelpPe.CtimeUtcDt) {
        $dbghelpInstallUtc = $dbghelpPe.CtimeUtcDt
    }
}

function Normalize-HexField([string]$raw) {
    if (-not $raw) { return '' }
    $v = $raw.Trim()
    if ($v -match '^0x[0-9a-fA-F]+$') { return $v.ToLowerInvariant() }
    if ($v -match '^[0-9a-fA-F]+$') { return '0x' + $v.ToLowerInvariant() }
    return $v
}

function Parse-WerEvent1000($props, [string]$msg) {
    $res = @{ AppName = ''; AppTsHex = ''; Module = ''; Code = ''; Offset = '' }
    if ($props -and $props.Count -ge 8) {
        try {
            $res.AppName  = [string]$props[0]
            $res.AppTsHex = Normalize-HexField ([string]$props[2])
            $res.Module   = ([string]$props[3]).Trim()
            $res.Code     = Normalize-HexField ([string]$props[6])
            $res.Offset   = Normalize-HexField ([string]$props[7])
        } catch {}
    }
    if ($msg) {
        if (-not $res.AppName) {
            $mApp = [regex]::Match($msg, '(?:Faulting application name|出错应用程序名称|错误应用程序名称|故障应用程序名称)\s*[:：]\s*([^\r\n,，]+)')
            if ($mApp.Success) { $res.AppName = $mApp.Groups[1].Value.Trim() }
        }
        if (-not $res.AppTsHex) {
            $mTs = [regex]::Match($msg, '(?:Faulting application time stamp|出错应用程序时间戳|错误应用程序时间戳|故障应用程序时间戳)\s*[:：]\s*(0x)?([0-9a-fA-F]{6,8})')
            if ($mTs.Success) { $res.AppTsHex = '0x' + $mTs.Groups[2].Value.ToLowerInvariant() }
        }
        if (-not $res.Module) {
            $mMod = [regex]::Match($msg, '(?:Faulting module name|出错模块名称|错误模块名称|故障模块名称)\s*[:：]\s*([^\r\n,，]+)')
            if ($mMod.Success) { $res.Module = $mMod.Groups[1].Value.Trim() }
        }
        if (-not $res.Code) {
            $mExc = [regex]::Match($msg, '(?:Exception code|异常代码)\s*[:：]\s*(0x[0-9a-fA-F]+)')
            if ($mExc.Success) { $res.Code = $mExc.Groups[1].Value.ToLowerInvariant() }
        }
        if (-not $res.Offset) {
            $mOff = [regex]::Match($msg, '(?:Fault offset|错误偏移量?|故障偏移量?|出错偏移量?)\s*[:：]\s*(0x[0-9a-fA-F]+)')
            if ($mOff.Success) { $res.Offset = $mOff.Groups[1].Value.ToLowerInvariant() }
        }
    }
    return $res
}

function Parse-WerEvent1001($props, [string]$msg) {
    $res = @{ AppName = ''; AppTsHex = '' }
    if ($msg) {
        $mP1 = [regex]::Match($msg, '(?m)^\s*P1\s*[:：]\s*(\S+)')
        if ($mP1.Success) { $res.AppName = $mP1.Groups[1].Value.Trim() }
        $mP3 = [regex]::Match($msg, '(?m)^\s*P3\s*[:：]\s*(0x)?([0-9a-fA-F]{6,8})\s*$')
        if ($mP3.Success) { $res.AppTsHex = '0x' + $mP3.Groups[2].Value.ToLowerInvariant() }
    }
    if ($props -and $props.Count -ge 8) {
        try {
            if (-not $res.AppName -and $props[5]) { $res.AppName = ([string]$props[5]).Trim() }
            if (-not $res.AppTsHex -and $props[7] -match '^(0x)?[0-9a-fA-F]{6,8}$') {
                $res.AppTsHex = Normalize-HexField ([string]$props[7])
            }
        } catch {}
    }
    return $res
}

function Test-WerStale([int]$evId, $evTimeUtc, $parsed) {
    if (($evId -eq 1000 -or $evId -eq 1001) -and $parsed -and $parsed.AppTsHex -match '^0x([0-9a-fA-F]{1,8})$') {
        $evTs = [uint32]0
        if ([uint32]::TryParse($Matches[1], [Globalization.NumberStyles]::HexNumber, [Globalization.CultureInfo]::InvariantCulture, [ref]$evTs)) {
            $refPe = $clientPe
            if ($parsed.AppName -match '(?i)dedicated_server' -and $serverPe -and $serverPe.ValidPe) { $refPe = $serverPe }
            if ($refPe -and $refPe.ValidPe -and $refPe.TimeDateStamp -ne 0 -and $evTs -ne $refPe.TimeDateStamp) {
                return ('old_build_ts=' + $parsed.AppTsHex)
            }
        }
    }
    if ($dbghelpInstallUtc -and $evTimeUtc) {
        try {
            if ($evTimeUtc -lt $dbghelpInstallUtc.AddMinutes(-5)) {
                return 'pre_starvejit'
            }
        } catch {}
    }
    return ''
}

function Record-WerEvent([int]$evId, $evTimeUtc, [string]$provider, [string]$bodyText, $props) {
    $parsed = if ($evId -eq 1000) { Parse-WerEvent1000 $props $bodyText } elseif ($evId -eq 1001) { Parse-WerEvent1001 $props $bodyText } else { $null }
    $staleWhy = Test-WerStale $evId $evTimeUtc $parsed
    $tsStr = if ($evTimeUtc) { $evTimeUtc.ToString('yyyy-MM-dd HH:mm:ssZ') } else { 'unknown-time' }
    $hdr = "[$tsStr] EventID=$evId Provider=$provider" + $(if ($staleWhy) { " [STALE:$staleWhy]" } else { '' })
    if ($staleWhy) {
        $werState.StaleCount++
        [void]$werStaleSb.AppendLine($hdr)
        [void]$werStaleSb.AppendLine($bodyText.Trim())
        [void]$werStaleSb.AppendLine('------------------------------------------------------------')
    } else {
        $werState.CrashFound = $true
        [void]$werSb.AppendLine($hdr)
        [void]$werSb.AppendLine($bodyText.Trim())
        [void]$werSb.AppendLine('------------------------------------------------------------')
        if (-not $werState.Summary -and $evId -eq 1000 -and $parsed) {
            $m = if ($parsed.Module) { $parsed.Module } else { '?' }
            $c = if ($parsed.Code) { $parsed.Code } else { '?' }
            $o = if ($parsed.Offset) { $parsed.Offset } else { '?' }
            $werState.Summary = "mod=$m code=$c off=$o"
        }
    }
}

$werHandled = $false
if ($env:SJ_DIAG_WER_XML -and (Test-Path -LiteralPath $env:SJ_DIAG_WER_XML)) {
    try {
        $rawXml = Read-TextShared $env:SJ_DIAG_WER_XML (512 * 1024)
        if ($rawXml) {
            $events = [xml]$rawXml
            $hits = 0
            foreach ($item in $events.Events.Event) {
                $evId = 0
                try { $evId = [int]$item.System.EventID } catch {}
                $prov = ''
                try { $prov = [string]$item.System.Provider.Name } catch {}
                $evTime = $null
                try {
                    $st = [string]$item.System.TimeCreated.SystemTime
                    if ($st) { $evTime = [DateTime]::Parse($st, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AdjustToUniversal) }
                } catch {}
                $propList = New-Object System.Collections.Generic.List[string]
                if ($item.EventData -and $item.EventData.Data) {
                    foreach ($d in @($item.EventData.Data)) {
                        if ($d -is [string]) { $propList.Add($d) }
                        elseif ($null -ne $d.InnerText) { $propList.Add([string]$d.InnerText) }
                        else { $propList.Add('') }
                    }
                }
                $body = if ($item.RenderingInfo -and $item.RenderingInfo.Message) { [string]$item.RenderingInfo.Message } else { $propList -join "`n" }
                if ($body -match '(?i)dontstarve|starvejit') {
                    $hits++
                    Record-WerEvent $evId $evTime $prov $body.Substring(0, [Math]::Min($body.Length, 1800)) $propList
                    if ($hits -ge 15) { break }
                }
            }
            $werHandled = $true
        }
    } catch {}
}

if (-not $werHandled) {
    try {
        $evts = Get-WinEvent -FilterHashtable @{ LogName = 'Application'; Id = 1000, 1001, 1026; StartTime = $since } -MaxEvents 150 -ErrorAction Stop
        $hits = 0
        foreach ($ev in $evts) {
            $msg = [string]$ev.Message
            $propVals = New-Object System.Collections.Generic.List[string]
            if ($ev.Properties) {
                foreach ($pr in $ev.Properties) {
                    $propVals.Add($(if ($null -ne $pr -and $null -ne $pr.Value) { [string]$pr.Value } else { '' }))
                }
            }
            $matchText = if ($msg) { $msg } else { $propVals -join ' ' }
            if ($matchText -match '(?i)dontstarve|starvejit') {
                $hits++
                $evUtc = if ($ev.TimeCreated) { $ev.TimeCreated.ToUniversalTime() } else { $null }
                Record-WerEvent ([int]$ev.Id) $evUtc ([string]$ev.ProviderName) $matchText $propVals
                if ($hits -ge 15) { break }
            }
        }
    } catch {
        # Fallback to wevtutil.exe (Win7 / PS2 compatibility)
        try {
            $wOut = & wevtutil.exe qe Application '/q:*[System[(EventID=1000 or EventID=1001) and TimeCreated[timediff(@SystemTime) <= 1209600000]]]' /c:25 /rd:true /f:xml /e:Events 2>$null
            if ($wOut) {
                # XML keeps event boundaries independent of the Windows display language.
                $events = [xml]($wOut -join "`n")
                $hits = 0
                foreach ($item in $events.Events.Event) {
                    $evId = 0
                    try { $evId = [int]$item.System.EventID } catch {}
                    $prov = ''
                    try { $prov = [string]$item.System.Provider.Name } catch {}
                    $evTime = $null
                    try {
                        $st = [string]$item.System.TimeCreated.SystemTime
                        if ($st) { $evTime = [DateTime]::Parse($st, [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::AdjustToUniversal) }
                    } catch {}
                    $propList = New-Object System.Collections.Generic.List[string]
                    if ($item.EventData -and $item.EventData.Data) {
                        foreach ($d in @($item.EventData.Data)) {
                            if ($d -is [string]) { $propList.Add($d) }
                            elseif ($null -ne $d.InnerText) { $propList.Add([string]$d.InnerText) }
                            else { $propList.Add('') }
                        }
                    }
                    $body = $propList -join "`n"
                    if (-not $body -and $item.EventData) { $body = [string]$item.EventData.InnerText }
                    if ($body -match '(?i)dontstarve|starvejit') {
                        $hits++
                        Record-WerEvent $evId $evTime $prov $body.Substring(0, [Math]::Min($body.Length, 1800)) $propList
                        if ($hits -ge 15) { break }
                    }
                }
            }
        } catch {}
    }
}

# Read-only Windows Defender detections / Operational log
try {
    $defEvts = Get-WinEvent -FilterHashtable @{ LogName = 'Microsoft-Windows-Windows Defender/Operational'; Id = 1116, 1117, 1118, 1119; StartTime = $since } -MaxEvents 40 -ErrorAction Stop
    foreach ($ev in $defEvts) {
        $msg = [string]$ev.Message
        if ($msg -match '(?i)dbghelp|starvejit|dontstarve') {
            $defenderBlockFound = $true
            [void]$werSb.AppendLine("[$($ev.TimeCreated.ToUniversalTime().ToString('yyyy-MM-dd HH:mm:ssZ'))] Defender EventID=$($ev.Id)")
            [void]$werSb.AppendLine($msg.Trim())
            [void]$werSb.AppendLine('------------------------------------------------------------')
        }
    }
} catch {}
try {
    if (Get-Command Get-MpThreatDetection -ErrorAction SilentlyContinue) {
        $threats = Get-MpThreatDetection -ErrorAction Stop
        foreach ($th in @($threats)) {
            $res = ($th.Resources -join '; ')
            if ($res -match '(?i)dbghelp|starvejit|dontstarve') {
                $defenderBlockFound = $true
                [void]$werSb.AppendLine("[Defender Threat] ThreatID=$($th.ThreatID) ActionSuccess=$($th.ActionSuccess) Resources=$res")
            }
        }
    }
} catch {}

$werCrashFound = [bool]$werState.CrashFound
$werStaleCount = [int]$werState.StaleCount
$werSummary = [string]$werState.Summary

if ($werCrashFound) {
    Add-Issue 'WER_CRASH_FOUND' ("Found Windows Application Error (Event 1000/1001) for DST" + $(if ($werSummary) { ": $werSummary" } else { '' })) ("在 Windows 事件查看器中发现饥荒崩溃记录" + $(if ($werSummary) { "（$werSummary）" } else { '' }) + "。")
}
if ($defenderBlockFound) {
    Add-Issue 'DEFENDER_OR_AV_BLOCK' 'Windows Defender recorded a threat/block event on dbghelp.dll / StarveJIT.' 'Windows Defender 拦截或隔离了 dbghelp.dll / StarveJIT！'
}

$werText = $werSb.ToString()
if ($werStaleSb.Length -gt 0) {
    if ($werText) { $werText += "`r`n" }
    $werText += "[STALE / PRE-STARVEJIT OR OLD-BUILD WER EVENTS ($werStaleCount)]`r`n" + $werStaleSb.ToString()
}
if ($werText.Length -gt 65536) { $werText = $werText.Substring(0, 65536) }

# ========================================================================
# 6. Build Full Human-Readable diagnosis-report.txt
# ========================================================================
$rep = New-Object System.Text.StringBuilder
[void]$rep.AppendLine('========================================================================')
[void]$rep.AppendLine("StarveJIT v$SJ_RELEASE - Windows x64 Diagnostic Report")
[void]$rep.AppendLine("Generated (UTC): $([DateTime]::UtcNow.ToString('yyyy-MM-dd HH:mm:ssZ'))")
if ($userNote) { [void]$rep.AppendLine("User Note: $userNote") }
[void]$rep.AppendLine('========================================================================')
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[DETECTED ISSUES]')
if ($issueDetails.Count -eq 0) {
    [void]$rep.AppendLine('  (none detected locally)')
} else {
    foreach ($idLine in $issueDetails) { [void]$rep.AppendLine("  * $idLine") }
}
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[VERSIONS SUMMARY]')
[void]$rep.AppendLine("  OS: $osProduct | DisplayVersion=$osDisplay | ReleaseId=$osRelease | Version=$osVerStr | Build=$osBuildFull | Edition=$osEdition | Arch=$osArch (proc=$procArch)")
if ($wineVer) { [void]$rep.AppendLine("  Wine/Proton: $wineVer") }
[void]$rep.AppendLine("  PowerShell: $psVer | .NET: $dotnetVer | CLR: $clrVer | ExecutionPolicy: $execPol")
[void]$rep.AppendLine("  curl.exe: $(if ($curlVer) { $curlVer } else { 'not found' })")
[void]$rep.AppendLine("  Locale: UI=$uiCulture | Culture=$sysCulture | ConsoleCP=$codepage | IsAdmin=$isAdmin")
[void]$rep.AppendLine("  CPU: $cpuModel ($cpuCores logical CPUs)")
[void]$rep.AppendLine(("  RAM: total={0:N1} GiB, avail={1:N1} GiB" -f ($ramTotal / 1GB), ($ramAvail / 1GB)))
foreach ($g in $gpus) { [void]$rep.AppendLine("  GPU: $($g.Name) | Driver=$($g.DriverVersion) ($($g.DriverDate)) | Status=$($g.Status)") }
[void]$rep.AppendLine("  Steam: version=$steamVersion | manifest=$steamManifestInfo")
[void]$rep.AppendLine("  DST: version.txt=$dstVersionTxt | appmanifest_322330 buildid=$appManifestBuild | client_log Version=$logDstVer | client_log SteamAppBuildID=$logSteamBuild")
[void]$rep.AppendLine("  StarveJIT dbghelp.dll: state=$dbghelpStateTag | embedded_ver=$(if($dbghelpPe){$dbghelpPe.EmbeddedStarveJitVer}else{''}) | targets=$(if($dbghelpPe){$dbghelpPe.EmbeddedDstTargets}else{''}) | FileVer=$(if($dbghelpPe){$dbghelpPe.FileVersion}else{''}) | sha256=$(if($dbghelpPe){$dbghelpPe.Sha256}else{''})")
[void]$rep.AppendLine("  StarveJIT Reporter: reporter.version=$reporterVer | exe_ver=$reporterExeVer | exe_sha256=$reporterExeSha")
[void]$rep.AppendLine("  StarveJIT Companion Mod (3853257361): dst_mods=$workshopVerInstalled | steam_workshop=$workshopVerSteam | payload=$workshopPayloadStatus | client_log_active=$logSjEngine (companion=$logSjCompanion)")
if ($workshopPayloadReport.Count -gt 0) {
    [void]$rep.AppendLine('[WORKSHOP 3853257361 PAYLOAD CHECK]')
    foreach ($wpLine in $workshopPayloadReport) { [void]$rep.AppendLine($wpLine) }
}
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[SYSTEM32 KEY DLL VERSIONS]')
foreach ($sLine in $sysDllReport) { [void]$rep.AppendLine($sLine) }
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[DST PATH DISCOVERY TRACE]')
foreach ($tLine in $trace) { [void]$rep.AppendLine($tLine) }
if ($appManifestInfo.Count -gt 0) {
    [void]$rep.AppendLine('[STEAM APPMANIFESTS]')
    foreach ($aLine in $appManifestInfo) { [void]$rep.AppendLine($aLine) }
}
if ($secondaryDstInfo.Count -gt 0) {
    [void]$rep.AppendLine('[SECONDARY DST INSTALLS]')
    foreach ($sdLine in $secondaryDstInfo) { [void]$rep.AppendLine($sdLine) }
}
[void]$rep.AppendLine('')
[void]$rep.AppendLine("[SELECTED DST DIR]: $(if ($dstDir) { $dstDir } else { '(not found)' })")
if ($clientPe -and $clientPe.Exists) {
    [void]$rep.AppendLine(("  bin64\dontstarve_steam_x64.exe: match=$buildMatchTag, pe=$($clientPe.Machine)/$($clientPe.PeType), ts=0x{0:x8}, img=0x{1:x8}, ep=0x{2:x8}, FileVer=$($clientPe.FileVersion), ProdVer=$($clientPe.ProductVersion), size=$($clientPe.Size), sha256=$($clientPe.Sha256), sig=$($clientPe.AuthSig)" -f $clientPe.TimeDateStamp, $clientPe.SizeOfImage, $clientPe.EntryPoint))
}
if ($serverPe -and $serverPe.Exists) {
    $srvMatch = ($serverPe.ValidPe -and $serverPe.MachineRaw -eq 0x8664 -and $serverPe.TimeDateStamp -eq $EXP_SERVER_TS -and $serverPe.SizeOfImage -eq $EXP_SERVER_SIZE -and $serverPe.EntryPoint -eq $EXP_SERVER_EP)
    [void]$rep.AppendLine(("  bin64\dontstarve_dedicated_server_nullrenderer_x64.exe: match=$srvMatch, pe=$($serverPe.Machine)/$($serverPe.PeType), ts=0x{0:x8}, img=0x{1:x8}, ep=0x{2:x8}, FileVer=$($serverPe.FileVersion), size=$($serverPe.Size), sha256=$($serverPe.Sha256)" -f $serverPe.TimeDateStamp, $serverPe.SizeOfImage, $serverPe.EntryPoint))
}
if ($dbghelpPe -and $dbghelpPe.Exists) {
    [void]$rep.AppendLine(("  bin64\dbghelp.dll: pe=$($dbghelpPe.Machine)/$($dbghelpPe.PeType), ts=0x{0:x8}, img=0x{1:x8}, ep=0x{2:x8}, size=$($dbghelpPe.Size), mtime=$($dbghelpPe.MtimeUtc), zone=$($dbghelpPe.ZoneId), sig=$($dbghelpPe.AuthSig), sha256=$($dbghelpPe.Sha256)" -f $dbghelpPe.TimeDateStamp, $dbghelpPe.SizeOfImage, $dbghelpPe.EntryPoint))
}
if ($dbghelpBakPe -and $dbghelpBakPe.Exists) {
    [void]$rep.AppendLine("  bin64\dbghelp.dll.bak: pe=$($dbghelpBakPe.Machine), size=$($dbghelpBakPe.Size), starvejit=$($dbghelpBakPe.HasStarveJitMarker), sha256=$($dbghelpBakPe.Sha256)")
}
if ($bin32ExePe -and $bin32ExePe.Exists) {
    [void]$rep.AppendLine(("  bin\dontstarve_steam.exe (32-bit): pe=$($bin32ExePe.Machine), ts=0x{0:x8}, FileVer=$($bin32ExePe.FileVersion), size=$($bin32ExePe.Size)" -f $bin32ExePe.TimeDateStamp))
}
if ($bin32DbghelpPe -and $bin32DbghelpPe.Exists) {
    [void]$rep.AppendLine("  bin\dbghelp.dll (32-bit folder!): pe=$($bin32DbghelpPe.Machine), starvejit=$($bin32DbghelpPe.HasStarveJitMarker), size=$($bin32DbghelpPe.Size), sha256=$($bin32DbghelpPe.Sha256)")
}
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[BIN64 LISTING]')
foreach ($bLine in $bin64Listing) { [void]$rep.AppendLine($bLine) }
if ($reporterDirListing.Count -gt 0) {
    [void]$rep.AppendLine('[BIN64\STARVEJIT LISTING]')
    foreach ($rLine in $reporterDirListing) { [void]$rep.AppendLine($rLine) }
}
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[SECURITY / OVERLAY / LAUNCHER PROCESSES]')
if ($foundProcs.Count -eq 0) { [void]$rep.AppendLine('  (none matched)') }
else { foreach ($pLine in $foundProcs) { [void]$rep.AppendLine($pLine) } }
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[STEAM 322330 LAUNCH OPTIONS]')
if ($launchOptsList.Count -eq 0) { [void]$rep.AppendLine('  (none)') }
else { foreach ($lo in $launchOptsList) { [void]$rep.AppendLine("  $lo") } }
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[LOCALAPPDATA\STARVEJIT & ENV VARS]')
[void]$rep.AppendLine("  reporting.disabled: $reportingDisabled")
[void]$rep.AppendLine("  cached envelopes: $($cachedEnvelopes.Count)")
foreach ($ce in $cachedEnvelopes) { [void]$rep.AppendLine($ce) }
[void]$rep.AppendLine("  starvejit_dst.log ($sjLogPath): $sjLogInfo")
[void]$rep.AppendLine("  starvejit_install.log ($installLogPath): $installLogInfo")
[void]$rep.AppendLine("  client_log.txt ($clientLogPath): $clientLogMeta")
try {
    Get-ChildItem env: | Where-Object { $_.Name -match '^(STARVEJIT_|SENTRY_ENVIRONMENT|TEMP|TMP|LOCALAPPDATA|PROCESSOR_ARCH)' } | Sort-Object Name | ForEach-Object {
        [void]$rep.AppendLine("  ENV $($_.Name)=$($_.Value)")
    }
} catch {}
[void]$rep.AppendLine('')
[void]$rep.AppendLine('[DMP FILES & RECENT SERVER LOGS]')
if ($dmpFiles.Count -eq 0) { [void]$rep.AppendLine('  (no .dmp files found)') }
else { foreach ($df in $dmpFiles) { [void]$rep.AppendLine($df) } }
foreach ($sl in $serverLogsMeta) { [void]$rep.AppendLine($sl) }
[void]$rep.AppendLine('')
[void]$rep.AppendLine("[LOADED MODS FROM CLIENT_LOG ($($logMods.Count))]")
foreach ($lm in $logMods) { [void]$rep.AppendLine($lm) }
if ($modOverrideIds.Count -gt 0) {
    [void]$rep.AppendLine("[ENABLED MOD IDS FROM MODOVERRIDES/MODSETTINGS ($($modOverrideIds.Count))]: " + ($modOverrideIds -join ', '))
}
if ($settingsSanitized) {
    [void]$rep.AppendLine('')
    [void]$rep.AppendLine('[SETTINGS.INI (SANITIZED)]')
    [void]$rep.AppendLine($settingsSanitized)
}

$diagReportText = $rep.ToString()

# ========================================================================
# 7. Build Non-Duplicating Sentry Envelope & Upload
# ========================================================================
$eventId = [Guid]::NewGuid().ToString('N').ToLowerInvariant()
$dsn = if ($env:SENTRY_DSN) { $env:SENTRY_DSN.Trim() } else { $DEFAULT_DSN }
$dsnMatch = [regex]::Match($dsn, '^(https?)://([a-zA-Z0-9]+)@([a-zA-Z0-9.-]+)(?::([0-9]{1,5}))?/([0-9]+)$')
$dsnValid = $false
$dsnUrl = ''
$dsnKey = ''
$dsnLocal = $false
if ($dsnMatch.Success) {
    $scheme = $dsnMatch.Groups[1].Value
    $dsnKey = $dsnMatch.Groups[2].Value
    $hostName = $dsnMatch.Groups[3].Value
    $portStr = $dsnMatch.Groups[4].Value
    $projId = $dsnMatch.Groups[5].Value
    $dsnLocal = ($scheme -eq 'http')
    if (-not $dsnLocal -or ($hostName -eq '127.0.0.1' -and $portStr)) {
        $dsnValid = $true
        $dsnUrl = "${scheme}://${hostName}" + $(if ($portStr) { ":$portStr" } else { '' }) + "/api/${projId}/envelope/"
    }
}
$sentryEnv = if ($env:SENTRY_ENVIRONMENT) { $env:SENTRY_ENVIRONMENT.Trim() } elseif ($dsnLocal) { 'development' } else { 'production' }

$primaryIssue = if ($issues.Count -gt 0) { $issues[0] } else { 'none' }
$msgSummary = if ($issues.Count -gt 0) { 'StarveJIT Windows diagnosis: ' + ($issues -join ', ') } else { 'StarveJIT Windows diagnosis: ok' }
$epochSec = [int64]([DateTime]::UtcNow - (New-Object DateTime(1970, 1, 1, 0, 0, 0, [DateTimeKind]::Utc))).TotalSeconds

$tags = New-JsonObj
Add-JsonStr $tags 'tool' 'diagnose'
Add-JsonStr $tags 'dst.platform' $platformTag
Add-JsonStr $tags 'dst.found' $(if ($dstDir) { 'yes' } else { 'no' })
Add-JsonStr $tags 'dst.build' $(if ($logDstVer) { $logDstVer } elseif ($dstVersionTxt) { $dstVersionTxt } else { 'unknown' })
Add-JsonStr $tags 'dst.build_match' $buildMatchTag
Add-JsonStr $tags 'dbghelp.state' $dbghelpStateTag
Add-JsonStr $tags 'wer.crash' $($werCrashFound = [bool]$werState.CrashFound
$werStaleCount = [int]$werState.StaleCount
$werSummary = [string]$werState.Summary

if ($werCrashFound) { 'yes' } else { 'no' })
Add-JsonStr $tags 'primary_issue' $primaryIssue
Add-JsonStr $tags 'os.build' $osBuildFull
if ($dbghelpPe -and $dbghelpPe.EmbeddedStarveJitVer) { Add-JsonStr $tags 'starvejit.dll_version' $dbghelpPe.EmbeddedStarveJitVer }

$ctxOs = New-JsonObj
Add-JsonStr $ctxOs 'name' $(if ($isWinPath) { 'Windows' } else { 'Linux' })
Add-JsonStr $ctxOs 'version' $osVerStr
Add-JsonStr $ctxOs 'build' $osBuildFull
Add-JsonStr $ctxOs 'product_name' $osProduct
Add-JsonStr $ctxOs 'display_version' $osDisplay
Add-JsonStr $ctxOs 'release_id' $osRelease
Add-JsonStr $ctxOs 'ubr' $osUbr
Add-JsonStr $ctxOs 'arch' $osArch
Add-JsonStr $ctxOs 'wine_version' $wineVer

$ctxDev = New-JsonObj
Add-JsonStr $ctxDev 'arch' $osArch
Add-JsonStr $ctxDev 'cpu_description' $cpuModel
Add-JsonNum $ctxDev 'processor_count' $cpuCores
Add-JsonNum $ctxDev 'memory_size' $ramTotal
Add-JsonNum $ctxDev 'free_memory' $ramAvail

$ctxGpu = New-JsonObj
Add-JsonStr $ctxGpu 'name' $primaryGpuName
Add-JsonStr $ctxGpu 'driver_version' $primaryGpuDriver

$ctxVer = New-JsonObj
Add-JsonStr $ctxVer 'powershell' $psVer
Add-JsonStr $ctxVer 'dotnet' $dotnetVer
Add-JsonStr $ctxVer 'clr' $clrVer
Add-JsonStr $ctxVer 'curl' $curlVer
Add-JsonStr $ctxVer 'steam_version' $steamVersion
Add-JsonStr $ctxVer 'steam_manifest' $steamManifestInfo
Add-JsonStr $ctxVer 'dst_version_txt' $dstVersionTxt
Add-JsonStr $ctxVer 'dst_appmanifest_buildid' $appManifestBuild
Add-JsonStr $ctxVer 'dst_log_version' $logDstVer
Add-JsonStr $ctxVer 'dst_log_steam_build' $logSteamBuild
Add-JsonStr $ctxVer 'dst_client_file_version' $(if ($clientPe) { $clientPe.FileVersion } else { '' })
Add-JsonStr $ctxVer 'dst_client_product_version' $(if ($clientPe) { $clientPe.ProductVersion } else { '' })
Add-JsonStr $ctxVer 'dst_client_pe_ts' $(if ($clientPe -and $clientPe.ValidPe) { '0x{0:x8}' -f $clientPe.TimeDateStamp } else { '' })
Add-JsonStr $ctxVer 'dst_client_pe_size' $(if ($clientPe -and $clientPe.ValidPe) { '0x{0:x8}' -f $clientPe.SizeOfImage } else { '' })
Add-JsonStr $ctxVer 'dst_client_pe_ep' $(if ($clientPe -and $clientPe.ValidPe) { '0x{0:x8}' -f $clientPe.EntryPoint } else { '' })
Add-JsonStr $ctxVer 'dst_server_file_version' $(if ($serverPe) { $serverPe.FileVersion } else { '' })
Add-JsonStr $ctxVer 'dst_server_pe_ts' $(if ($serverPe -and $serverPe.ValidPe) { '0x{0:x8}' -f $serverPe.TimeDateStamp } else { '' })
Add-JsonStr $ctxVer 'dst_server_pe_size' $(if ($serverPe -and $serverPe.ValidPe) { '0x{0:x8}' -f $serverPe.SizeOfImage } else { '' })
Add-JsonStr $ctxVer 'dst_server_pe_ep' $(if ($serverPe -and $serverPe.ValidPe) { '0x{0:x8}' -f $serverPe.EntryPoint } else { '' })
Add-JsonStr $ctxVer 'starvejit_dll_embedded' $(if ($dbghelpPe) { $dbghelpPe.EmbeddedStarveJitVer } else { '' })
Add-JsonStr $ctxVer 'starvejit_dll_file_version' $(if ($dbghelpPe) { $dbghelpPe.FileVersion } else { '' })
Add-JsonStr $ctxVer 'starvejit_dll_sha256' $(if ($dbghelpPe) { $dbghelpPe.Sha256 } else { '' })
Add-JsonStr $ctxVer 'starvejit_reporter_version' $reporterVer
Add-JsonStr $ctxVer 'starvejit_reporter_exe_version' $reporterExeVer
Add-JsonStr $ctxVer 'starvejit_workshop_dst' $workshopVerInstalled
Add-JsonStr $ctxVer 'starvejit_workshop_steam' $workshopVerSteam
Add-JsonStr $ctxVer 'starvejit_log_engine' $logSjEngine
Add-JsonStr $ctxVer 'starvejit_log_companion' $logSjCompanion
foreach ($dll in $sysDllNames) {
    Add-JsonStr $ctxVer ('sys_' + $dll.Replace('.', '_')) $sysDllVersions[$dll]
}

$ctxDiag = New-JsonObj
Add-JsonBool $ctxDiag 'is_admin' $isAdmin
Add-JsonStr  $ctxDiag 'execution_policy' $execPol
Add-JsonStr  $ctxDiag 'ui_culture' $uiCulture
Add-JsonStr  $ctxDiag 'codepage' $codepage
Add-JsonBool $ctxDiag 'dst_running' $dstRunning
Add-JsonBool $ctxDiag 'reporting_disabled' $reportingDisabled
Add-JsonNum  $ctxDiag 'cached_envelopes' $cachedEnvelopes.Count
Add-JsonNum  $ctxDiag 'loaded_mod_count' $logMods.Count
Add-JsonStr  $ctxDiag 'av_detected' ($avLabels -join ', ')
Add-JsonStr  $ctxDiag 'third_party_proxies' ($thirdPartyProxies -join ', ')
Add-JsonStr  $ctxDiag 'wer_summary' $werSummary
Add-JsonNum  $ctxDiag 'wer_stale_count' $werStaleCount
Add-JsonStr  $ctxDiag 'workshop_payload_status' $workshopPayloadStatus
Add-JsonNum  $ctxDiag 'dst_install_count' $dstDirs.Count

$contexts = New-JsonObj
Add-JsonRaw $contexts 'os' (To-JsonObj $ctxOs)
Add-JsonRaw $contexts 'device' (To-JsonObj $ctxDev)
if ($ctxGpu.Count -gt 0) { Add-JsonRaw $contexts 'gpu' (To-JsonObj $ctxGpu) }
Add-JsonRaw $contexts 'versions' (To-JsonObj $ctxVer)
Add-JsonRaw $contexts 'diagnose' (To-JsonObj $ctxDiag)

$extra = New-JsonObj
Add-JsonRaw $extra 'detected_issues' (To-JsonStrArray $issues)
if ($userNote) { Add-JsonStr $extra 'user_note' $userNote }
if ($modsMap.Count -gt 0) {
    $mj = New-JsonObj
    foreach ($mk in ($modsMap.Keys | Sort-Object)) { Add-JsonStr $mj $mk $modsMap[$mk] }
    Add-JsonRaw $extra 'mods' (To-JsonObj $mj)
}

$evt = New-JsonObj
Add-JsonStr $evt 'event_id' $eventId
Add-JsonNum $evt 'timestamp' $epochSec
Add-JsonStr $evt 'level' $(if ($issues.Count -gt 0) { 'warning' } else { 'info' })
Add-JsonStr $evt 'platform' 'other'
Add-JsonStr $evt 'release' ("starvejit@" + $SJ_RELEASE)
Add-JsonStr $evt 'environment' $sentryEnv
Add-JsonStr $evt 'message' $msgSummary
Add-JsonRaw $evt 'tags' (To-JsonObj $tags)
Add-JsonRaw $evt 'contexts' (To-JsonObj $contexts)
Add-JsonRaw $evt 'extra' (To-JsonObj $extra)
Add-JsonRaw $evt 'fingerprint' (To-JsonStrArray @('StarveJITDiagnose', $primaryIssue))
$eventJson = To-JsonObj $evt

# Assemble Sentry Envelope in exact UTF-8 bytes
$ms = New-Object System.IO.MemoryStream
function Write-EnvLine([string]$s) {
    $b = $utf8NoBom.GetBytes($s + "`n")
    $ms.Write($b, 0, $b.Length)
}
function Add-EnvItem([string]$itemType, [string]$fileName, [string]$textPayload) {
    $bytes = $utf8NoBom.GetBytes($textPayload)
    $meta = New-JsonObj
    Add-JsonStr $meta 'type' $itemType
    Add-JsonNum $meta 'length' $bytes.Length
    if ($fileName) {
        Add-JsonStr $meta 'filename' $fileName
        Add-JsonStr $meta 'attachment_type' 'event.attachment'
        Add-JsonStr $meta 'content_type' 'text/plain'
    }
    Write-EnvLine (To-JsonObj $meta)
    $ms.Write($bytes, 0, $bytes.Length)
    $ms.WriteByte(10)
}

$envHdr = New-JsonObj
Add-JsonStr $envHdr 'event_id' $eventId
Add-JsonStr $envHdr 'dsn' $dsn
Write-EnvLine (To-JsonObj $envHdr)
Add-EnvItem 'event' '' $eventJson
Add-EnvItem 'attachment' 'diagnosis-report.txt' $diagReportText
if ($sjLogText)      { Add-EnvItem 'attachment' 'starvejit_dst.log' $sjLogText }
if ($installLogText) { Add-EnvItem 'attachment' 'starvejit_install.log' $installLogText }
if ($clientLogText)  { Add-EnvItem 'attachment' 'client_log.txt' $clientLogText }
if ($werText)       { Add-EnvItem 'attachment' 'wer-events.txt' $werText }
$envelopeBytes = $ms.ToArray()
$ms.Dispose()

# ========================================================================
# 8. Keep technical details and secondary findings in the report.
# ========================================================================
if ($consoleIssues.Count -gt 0) { Write-Host $consoleIssues[0] }

# ========================================================================
# 9. Upload Envelope (HttpWebRequest TLS 1.2 -> curl.exe fallback) or Save
# ========================================================================
$uploaded = $false
$uploadErr = ''
$httpStatus = 0
$authHdr = "Sentry sentry_version=7, sentry_key=$dsnKey, sentry_client=starvejit-diagnose/$SJ_RELEASE"

if (-not $noUpload) {
    if (-not $dsnValid) {
        $uploadErr = 'Invalid SENTRY_DSN'
    } else {
        # Enable TLS 1.2 (numeric 3072 works on Win7 / .NET 4.0+ as well as Win10/11)
        try { [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor 3072 }
        catch { try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]3072 } catch {} }

        try {
            $req = [System.Net.HttpWebRequest]::Create($dsnUrl)
            $req.Method = 'POST'
            $req.ContentType = 'application/x-sentry-envelope'
            $req.Timeout = 20000
            $req.ReadWriteTimeout = 20000
            $req.AllowAutoRedirect = $false
            $req.Headers.Add('X-Sentry-Auth', $authHdr)
            if ($dsnLocal) {
                $req.Proxy = $null
            } else {
                try {
                    $proxy = [System.Net.WebRequest]::GetSystemWebProxy()
                    if ($proxy) {
                        $proxy.Credentials = [System.Net.CredentialCache]::DefaultCredentials
                        $req.Proxy = $proxy
                    }
                } catch {}
            }
            $req.ContentLength = $envelopeBytes.Length
            $rs = $req.GetRequestStream()
            $rs.Write($envelopeBytes, 0, $envelopeBytes.Length)
            $rs.Close()
            $resp = $req.GetResponse()
            $httpStatus = [int]$resp.StatusCode
            $resp.Close()
            if ($httpStatus -ge 200 -and $httpStatus -lt 300) { $uploaded = $true }
        } catch [System.Net.WebException] {
            if ($_.Exception.Response) {
                try { $httpStatus = [int]$_.Exception.Response.StatusCode } catch {}
            }
            $uploadErr = $_.Exception.Message
        } catch {
            $uploadErr = $_.Exception.Message
        }

        # Fallback to curl.exe (Win10 1803+ / Win11) if .NET TLS/HTTP failed
        if (-not $uploaded) {
            try {
                $curlCmd = Get-Command 'curl.exe' -ErrorAction Stop
                if ($curlCmd) {
                    $envFile = Join-Path $workDir 'diag.envelope'
                    [IO.File]::WriteAllBytes($envFile, $envelopeBytes)
                    $cArgs = @('-sS', '-m', '20', '-o', 'NUL', '-w', '%{http_code}', '-X', 'POST',
                               '-H', 'Content-Type: application/x-sentry-envelope',
                               '-H', "X-Sentry-Auth: $authHdr",
                               '--data-binary', "@$envFile")
                    if ($dsnLocal) { $cArgs += @('--noproxy', '*') }
                    $cArgs += $dsnUrl
                    $codeOut = & $curlCmd.Path @cArgs 2>$null
                    if ($codeOut -match '^\d{3}$') {
                        $httpStatus = [int]$codeOut
                        if ($httpStatus -ge 200 -and $httpStatus -lt 300) {
                            $uploaded = $true
                            $uploadErr = ''
                        }
                    }
                }
            } catch {}
        }
    }
}

$shortId = $eventId.Substring(0, 8)
if ($uploaded) {
    Write-Host (Get-DiagText "诊断编号: $eventId" "Report ID: $eventId")
    if ($savePath) {
        [IO.File]::WriteAllText($savePath, $diagReportText, $utf8NoBom)
    }
} else {
    if (-not $noUpload) {
        $diagReportText += "`r`n[UPLOAD FAILED] HTTP $httpStatus $uploadErr`r`n"
    }
    $localFile = $savePath
    if (-not $localFile) {
        $desk = [Environment]::GetFolderPath('Desktop')
        if ($desk -and (Test-Path -LiteralPath $desk)) {
            $localFile = Join-Path $desk "starvejit-diagnosis-$shortId.txt"
        } else {
            $localFile = Join-Path ([IO.Path]::GetTempPath()) "starvejit-diagnosis-$shortId.txt"
        }
    }
    try {
        [IO.File]::WriteAllText($localFile, $diagReportText, $utf8NoBom)
    } catch {
        $localFile = Join-Path ([IO.Path]::GetTempPath()) "starvejit-diagnosis-$shortId.txt"
        [IO.File]::WriteAllText($localFile, $diagReportText, $utf8NoBom)
    }
    if ($noUpload) {
        Write-Host (Get-DiagText '报告已保存：' 'Report saved to:')
    } else {
        Write-Host (Get-DiagText '上传失败，报告已保存到本机：' 'Upload failed. Local report saved to:')
    }
    Write-Host $localFile
}
if (-not $env:SJ_DIAG_NO_PAUSE) {
    Write-Host (Get-DiagText '按任意键退出。' 'Press any key to exit.')
}

if ($psDoneFlg) {
    try { [IO.File]::WriteAllText($psDoneFlg, "ok`n", $utf8NoBom) } catch {}
}
exit 0
