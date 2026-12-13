# Run in Windows PowerShell 5.1 with -Package pointing at the extracted
# win64-dst release folder. All targets are disposable, no Steam required.
param([Parameter(Mandatory=$true)][string]$Package)
$ErrorActionPreference = 'Stop'
$env:STARVEJIT_REPORTS = '0'
$source = (Get-Item -LiteralPath $Package).FullName
$root = Join-Path ([IO.Path]::GetTempPath()) ("SJ test " + [guid]::NewGuid().ToString('N'))
$game = Join-Path $root "库 [A]!\Program Files (x86)\Steam\steamapps\common\Don't Starve Together"
$bin = Join-Path $game 'bin64'
$dll = Join-Path $bin 'dbghelp.dll'
$reporter = Join-Path $bin 'StarveJIT\StarveJITReporter.exe'
$expected = (Get-FileHash -LiteralPath "$source\dbghelp.dll").Hash

function Invoke-Setup([string]$Action, [string]$Target, [bool]$ShouldPass = $true) {
    $cmd = Join-Path $packageCopy ($Action + '_windows.bat')
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $env:ComSpec
    $start.Arguments = '/d /v:off /s /c ""' + $cmd + '" "' + $Target + '" <nul >"' + $root + '\setup.log" 2>&1"'
    $start.UseShellExecute = $false
    $proc = [Diagnostics.Process]::Start($start)
    if (-not $proc.WaitForExit(30000)) { throw "Setup timed out ($Action)" }
    if (($proc.ExitCode -eq 0) -ne $ShouldPass) {
        Get-Content -LiteralPath "$root\setup.log" -Encoding UTF8
        throw "Unexpected $Action exit code $($proc.ExitCode)"
    }
    if ([IO.File]::Exists("$game\bin\dbghelp.dll")) { throw 'Modified 32-bit client' }
}

try {
    [void][IO.Directory]::CreateDirectory($bin)
    [void][IO.Directory]::CreateDirectory("$game\bin")
    [IO.File]::WriteAllText("$game\bin\dontstarve_steam.exe", '')
    $packageCopy = Join-Path $root '解压 ! [package]'
    Copy-Item -LiteralPath $source -Destination $packageCopy -Recurse
    Invoke-Setup install $game $false
    if ([IO.File]::Exists($dll)) { throw 'Installed into 32-bit-only game' }
    [IO.File]::WriteAllText("$bin\dontstarve_steam_x64.exe", '')

    foreach ($mode in 'PowerShell', 'batch') {
        if ($mode -eq 'batch') { Remove-Item -LiteralPath "$packageCopy\install.ps1" }
        [IO.File]::WriteAllText($dll, 'other DLL')
        [IO.File]::WriteAllText("$dll.bak", 'old backup')
        Invoke-Setup install $game $false
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::ReadAllText("$dll.bak") -ne 'old backup') { throw 'Overwrote existing DLL or backup' }
        [IO.File]::Delete("$dll.bak")

        if ($mode -eq 'PowerShell') {
            $lock = [IO.File]::Open($dll, 'Open', 'Read', 'Read')
            try { Invoke-Setup install $game $false } finally { $lock.Dispose() }
            if ([IO.File]::Exists($reporter) -or [IO.File]::ReadAllText($dll) -ne 'other DLL') {
                throw 'Failed to roll back a locked install'
            }
        }
        Invoke-Setup install $game
        Invoke-Setup install $bin
        if ((Get-FileHash -LiteralPath $dll).Hash -ne $expected -or -not [IO.File]::Exists($reporter)) {
            throw 'Incomplete installation'
        }
        Invoke-Setup uninstall $bin
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::Exists("$dll.bak") -or [IO.File]::Exists($reporter)) { throw 'Incomplete removal' }
        "PASS $mode setup, backup, upgrade and repeated removal"
    }
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Force -Recurse }
}
