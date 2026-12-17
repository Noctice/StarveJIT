# Build the Windows and Proton reporter without an external SDK. The DSN must be a public client key,
# never a Sentry auth token. Output is ignored by git and used by both packagers.
param(
    [string] $Dsn = $env:SENTRY_DSN,
    [string] $Generator = "Visual Studio 17 2022"
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Dsn) { $Dsn = (Get-Content -Raw (Join-Path $root 'dst/reporter/dsn.txt')).Trim() }
if ($Dsn -cnotmatch '^https://[a-zA-Z0-9]+@[a-zA-Z0-9.-]+(:[0-9]{1,5})?/[0-9]+$') {
    throw 'Set SENTRY_DSN to an HTTPS public project DSN.'
}
$build = Join-Path $root 'build/reporter'
$prefix = Join-Path $root 'lib/win64'
$options = @('-DSJ_REPORTER_TESTS=OFF')
cmake -S "$root/dst/reporter" -B $build -G $Generator -A x64 @options
if ($LASTEXITCODE) { throw 'Reporter configure failed' }
cmake --build $build --config RelWithDebInfo --parallel 6
if ($LASTEXITCODE) { throw 'Reporter build failed' }
cmake --install $build --config RelWithDebInfo --prefix $prefix
if ($LASTEXITCODE) { throw 'Reporter install failed' }
[IO.File]::WriteAllText("$prefix/StarveJIT/dsn.txt", $Dsn, [Text.Encoding]::ASCII)
