$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path
foreach ($config in @('Debug', 'Release')) {
    $test = Join-Path $repo "artifacts\$config\AltTabC.Tests.exe"
    if (-not (Test-Path -LiteralPath $test)) { throw "Build first: $test" }
    & $test
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
