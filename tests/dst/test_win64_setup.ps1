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
$testTemp = Join-Path $root 'temp'
$installLog = Join-Path $testTemp 'starvejit_install.log'

function Invoke-Setup([string]$Action, [string]$Target, [bool]$ShouldPass = $true, [string]$PkgDir = $script:packageCopy) {
    $cmd = Join-Path $PkgDir ($Action + '_windows.bat')
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $env:ComSpec
    if ($Target) {
        $start.Arguments = '/d /v:off /s /c ""' + $cmd + '" "' + $Target + '" <nul >"' + $root + '\setup.log" 2>&1"'
    } else {
        $start.Arguments = '/d /v:off /s /c ""' + $cmd + '" <nul >"' + $root + '\setup.log" 2>&1"'
    }
    $start.UseShellExecute = $false
    $start.EnvironmentVariables['TEMP'] = $testTemp
    $start.EnvironmentVariables['TMP'] = $testTemp
    $proc = [Diagnostics.Process]::Start($start)
    if (-not $proc.WaitForExit(30000)) { throw "Setup timed out ($Action)" }
    if (($proc.ExitCode -eq 0) -ne $ShouldPass) {
        Get-Content -LiteralPath "$root\setup.log" -Encoding UTF8
        throw "Unexpected $Action exit code $($proc.ExitCode)"
    }
    if ([IO.File]::Exists("$game\bin\dbghelp.dll")) { throw 'Modified 32-bit client' }
}

function Get-LastInstallLogLine {
    if (-not [IO.File]::Exists($installLog)) { throw "Missing install log: $installLog" }
    $lines = [IO.File]::ReadAllLines($installLog, [Text.Encoding]::UTF8) | Where-Object { $_.Trim().Length -gt 0 }
    if (-not $lines -or $lines.Count -eq 0) { throw "Empty install log: $installLog" }
    return $lines[$lines.Count - 1]
}

try {
    [void][IO.Directory]::CreateDirectory($bin)
    [void][IO.Directory]::CreateDirectory("$game\bin")
    [void][IO.Directory]::CreateDirectory($testTemp)
    [IO.File]::WriteAllText("$game\bin\dontstarve_steam.exe", '')
    $script:packageCopy = Join-Path $root '解压 ! [package]'
    Copy-Item -LiteralPath $source -Destination $script:packageCopy -Recurse
    Invoke-Setup install $game $false
    if ([IO.File]::Exists($dll)) { throw 'Installed into 32-bit-only game' }
    [IO.File]::WriteAllText("$bin\dontstarve_steam_x64.exe", '')

    # Unit-test install.ps1 helper functions via AST (SHA256SUMS exact token,
    # multi-library buildid ranking, MinGW libssp-0/libgomp-1 rejection).
    $psScript = Join-Path $source 'install.ps1'
    if ([IO.File]::Exists($psScript)) {
        $tokens = $null; $errors = $null
        $ast = [System.Management.Automation.Language.Parser]::ParseFile($psScript, [ref]$tokens, [ref]$errors)
        if ($errors -and $errors.Count -gt 0) { throw "Parse errors in install.ps1: $($errors[0].Message)" }
        $helperNames = @('Normalize-DstDir', 'Read-ManifestInfo', 'Find-DstTargets', 'Get-ExpectedSha256', 'Test-StarveJitProxy')
        $funcDefs = $ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and ($helperNames -contains $n.Name) }, $false)
        foreach ($fn in $funcDefs) { Invoke-Expression $fn.Extent.Text }

        # Med #6: SHA256SUMS exact filename token matching (and reject prefix/suffix spoofs)
        $h1 = 'a' * 64
        $h2 = 'b' * 64
        $shaSample = "$h1  other-StarveJIT-v1.1.3-win64-dst.zip`r`n" +
                     "$h1  StarveJIT-v1.1.3-win64-dst.zip.sig`r`n" +
                     "$h1  ./StarveJIT-v1.1.3-win64-dst.zip`r`n" +
                     "$h2 *StarveJIT-v1.1.3-win64-dst.zip`r`n"
        if ((Get-ExpectedSha256 $shaSample 'StarveJIT-v1.1.3-win64-dst.zip') -ne $h2) {
            throw 'Get-ExpectedSha256 failed exact binary-mode match'
        }
        $shaSpoofOnly = "$h1  other-StarveJIT-v1.1.3-win64-dst.zip`n$h1  StarveJIT-v1.1.3-win64-dst.zip.sig`n"
        if ($null -ne (Get-ExpectedSha256 $shaSpoofOnly 'StarveJIT-v1.1.3-win64-dst.zip')) {
            throw 'Get-ExpectedSha256 matched substring spoof!'
        }
        $psText = [IO.File]::ReadAllText($psScript, [Text.Encoding]::UTF8)
        if ($psText -notmatch 'Missing SHA256SUMS\.txt') {
            throw 'install.ps1 must fail closed when SHA256SUMS.txt is missing'
        }

        # Med #4 / #51: Multi-library highest appmanifest_322330 buildid preference
        $libOld = Join-Path $root 'LibOld'
        $libNew = Join-Path $root 'LibNew'
        $gOld = Join-Path $libOld "steamapps\common\Don't Starve Together"
        $gNew = Join-Path $libNew "steamapps\common\Don't Starve Together"
        [void][IO.Directory]::CreateDirectory((Join-Path $gOld 'bin64'))
        [void][IO.Directory]::CreateDirectory((Join-Path $gNew 'bin64'))
        [IO.File]::WriteAllText((Join-Path $gOld 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $gNew 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $libOld 'steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"16244386`"`n}`n")
        [IO.File]::WriteAllText((Join-Path $libNew 'steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"27075228`"`n}`n")
        $o32 = $null
        $ranked = @(Find-DstTargets -Libs @($libOld, $libNew) -Explicit '' -Only32Out ([ref]$o32))
        $idxOld = [Array]::IndexOf($ranked, $gOld)
        $idxNew = [Array]::IndexOf($ranked, $gNew)
        if ($idxNew -lt 0 -or $idxOld -lt 0 -or $idxNew -gt $idxOld) {
            throw "Find-DstTargets failed to rank higher buildid first: $($ranked -join ', ')"
        }
        'PASS install.ps1 AST unit tests (SHA256SUMS exact token, fail-closed, multi-library buildid ranking)'
    }

    foreach ($mode in 'PowerShell', 'batch') {
        if ($mode -eq 'batch') { Remove-Item -LiteralPath "$($script:packageCopy)\install.ps1" }
        [IO.File]::WriteAllText($dll, 'other DLL')
        [IO.File]::WriteAllText("$dll.bak", 'old backup')
        Invoke-Setup install $game $false
        if ((Get-LastInstallLogLine) -notmatch 'conflict_existing_bak') {
            throw "Expected conflict_existing_bak in install log for $mode"
        }
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::ReadAllText("$dll.bak") -ne 'old backup') { throw 'Overwrote existing DLL or backup' }
        [IO.File]::Delete("$dll.bak")

        # Med #4: Locked-file rollback MUST work for BOTH PowerShell AND batch modes!
        $lock = [IO.File]::Open($dll, 'Open', 'Read', 'Read')
        try { Invoke-Setup install $game $false } finally { $lock.Dispose() }
        if ([IO.File]::Exists($reporter) -or [IO.Directory]::Exists((Join-Path $bin 'StarveJIT')) -or
            [IO.File]::Exists("$dll.bak") -or [IO.File]::ReadAllText($dll) -ne 'other DLL') {
            throw "Failed to roll back a locked install ($mode)"
        }
        $rbLine = Get-LastInstallLogLine
        if ($rbLine -notmatch 'result=rolled_back') {
            throw "Expected result=rolled_back in install log ($mode), got: $rbLine"
        }

        # Retry after closing lock must succeed (not wedged in :conflict)
        Invoke-Setup install $game
        $okLine = Get-LastInstallLogLine
        if ($okLine -notmatch 'result=ok' -or $okLine -notmatch 'source_check=ok') {
            throw "Expected result=ok & source_check=ok in install log ($mode), got: $okLine"
        }
        # Low #8: Trailing backslash on bin64\ and bin64\\
        Invoke-Setup install ($bin + '\')
        if ((Get-FileHash -LiteralPath $dll).Hash -ne $expected -or -not [IO.File]::Exists($reporter)) {
            throw "Incomplete installation ($mode)"
        }
        Invoke-Setup uninstall ($bin + '\')
        Invoke-Setup uninstall $game
        if ([IO.File]::ReadAllText($dll) -ne 'other DLL' -or
            [IO.File]::Exists("$dll.bak") -or [IO.File]::Exists($reporter)) { throw "Incomplete removal ($mode)" }

        # Low #9: Reject libssp-0.dll and libgomp-1.dll MinGW runtime dependencies
        $origDllBytes = [IO.File]::ReadAllBytes("$source\dbghelp.dll")
        foreach ($badRt in 'libssp-0.dll', 'libgomp-1.dll') {
            $badPkg = Join-Path $root ("bad_" + $mode + "_" + $badRt)
            Copy-Item -LiteralPath $script:packageCopy -Destination $badPkg -Recurse
            $extra = [Text.Encoding]::ASCII.GetBytes("`0" + $badRt + "`0")
            $combined = New-Object byte[] ($origDllBytes.Length + $extra.Length)
            [Array]::Copy($origDllBytes, 0, $combined, 0, $origDllBytes.Length)
            [Array]::Copy($extra, 0, $combined, $origDllBytes.Length, $extra.Length)
            [IO.File]::WriteAllBytes((Join-Path $badPkg 'dbghelp.dll'), $combined)
            Invoke-Setup install $game $false $badPkg
            if ([IO.File]::ReadAllText($dll) -ne 'other DLL') {
                throw "Accepted $badRt DLL in $mode mode!"
            }
            $rtLine = Get-LastInstallLogLine
            if ($rtLine -notmatch 'mingw_runtime') {
                throw "Expected mingw_runtime in install log ($mode/$badRt), got: $rtLine"
            }
        }

        # #51: Missing source dbghelp.dll (simulating AV quarantine) logs source_check=missing_dll
        $missPkg = Join-Path $root ("miss_" + $mode)
        Copy-Item -LiteralPath $script:packageCopy -Destination $missPkg -Recurse
        Remove-Item -LiteralPath (Join-Path $missPkg 'dbghelp.dll')
        Invoke-Setup install $game $false $missPkg
        $missLine = Get-LastInstallLogLine
        if ($missLine -notmatch 'source_check=missing_dll') {
            throw "Expected source_check=missing_dll in install log ($mode), got: $missLine"
        }

        "PASS $mode setup, rollback, trailing backslash, MinGW rejection, logging, backup, upgrade and repeated removal"
    }

    # Med #4 / #51: Live batch multi-library buildid scan via two free subst drives
    $freeLetters = @('V','W','X','Y','T','S','R','Q','P') | Where-Object { -not (Test-Path ($_ + ':\')) }
    if ($freeLetters.Count -ge 2) {
        $dOld = $freeLetters[0]
        $dNew = $freeLetters[1]
        $subOld = Join-Path $root 'subst_old'
        $subNew = Join-Path $root 'subst_new'
        $sOldGame = Join-Path $subOld "SteamLibrary\steamapps\common\Don't Starve Together"
        $sNewGame = Join-Path $subNew "SteamLibrary\steamapps\common\Don't Starve Together"
        [void][IO.Directory]::CreateDirectory((Join-Path $sOldGame 'bin64'))
        [void][IO.Directory]::CreateDirectory((Join-Path $sNewGame 'bin64'))
        [IO.File]::WriteAllText((Join-Path $sOldGame 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $sNewGame 'bin64\dontstarve_steam_x64.exe'), 'MZ')
        [IO.File]::WriteAllText((Join-Path $subOld 'SteamLibrary\steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"16244386`"`n}`n")
        [IO.File]::WriteAllText((Join-Path $subNew 'SteamLibrary\steamapps\appmanifest_322330.acf'), "`"AppState`"`n{`n`t`"installdir`"`t`"Don't Starve Together`"`n`t`"buildid`"`t`"999999999`"`n}`n")
        & subst "${dOld}:" $subOld
        & subst "${dNew}:" $subNew
        try {
            Invoke-Setup install '' $true
            if ([IO.File]::Exists((Join-Path $sOldGame 'bin64\dbghelp.dll'))) {
                throw "batch scan picked older buildid on ${dOld}: instead of ${dNew}:"
            }
            if (-not [IO.File]::Exists((Join-Path $sNewGame 'bin64\dbghelp.dll'))) {
                throw "batch scan failed to install into higher buildid on ${dNew}:"
            }
            Invoke-Setup uninstall '' $true
            if ([IO.File]::Exists((Join-Path $sNewGame 'bin64\dbghelp.dll'))) {
                throw "batch uninstall failed to remove from higher buildid on ${dNew}:"
            }
            "PASS batch multi-library buildid scan (${dNew}: 999999999 beats ${dOld}: 16244386)"
        } finally {
            & subst "${dOld}:" /d 2>$null
            & subst "${dNew}:" /d 2>$null
        }
    }
} finally {
    if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Force -Recurse }
}
