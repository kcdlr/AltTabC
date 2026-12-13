[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release', 'Both')]
    [string]$Configuration = 'Both',
    [switch]$SkipTests,
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$Version = '0.0.0',
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $MyInvocation.MyCommand.Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'vswhere.exe was not found.' }
$vs = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -property installationPath
if (-not $vs) { throw 'Visual Studio Build Tools with MSBuild were not found.' }
$msbuild = Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
$diagnosticLaunchers = @(
    'Start-AltTabC-Diagnostics.cmd',
    'Start-AltTabC-Diagnostics.ps1'
)
$configurations = if ($Configuration -eq 'Both') { @('Debug', 'Release') } else { @($Configuration) }
if ($OutputDirectory -and $Configuration -eq 'Both') {
    throw '-OutputDirectory requires a single configuration.'
}
$versionParts = $Version.Split('.')
foreach ($config in $configurations) {
    $outputDirectoryForConfig = if ($OutputDirectory) {
        [IO.Path]::GetFullPath($OutputDirectory)
    } else {
        Join-Path $repo "artifacts\$config"
    }
    $arguments = @(
        (Join-Path $repo 'AltTabC.sln'), '/m', '/t:Build', "/p:Configuration=$config",
        '/p:Platform=x64', "/p:AltTabCVersion=$Version",
        "/p:VersionMajor=$($versionParts[0])", "/p:VersionMinor=$($versionParts[1])",
        "/p:VersionPatch=$($versionParts[2])", '/nologo', '/verbosity:minimal'
    )
    if ($OutputDirectory) {
        $arguments += '/p:OutDir=' + $outputDirectoryForConfig.TrimEnd('\') + '\'
    }
    & $msbuild @arguments
    if ($LASTEXITCODE -ne 0) { throw "$config build failed." }
    foreach ($launcher in $diagnosticLaunchers) {
        Copy-Item -LiteralPath (Join-Path $repo "tools\$launcher") `
                  -Destination (Join-Path $outputDirectoryForConfig $launcher) -Force
    }
    if (-not $SkipTests) {
        & (Join-Path $outputDirectoryForConfig 'AltTabC.Tests.exe')
        if ($LASTEXITCODE -ne 0) { throw "$config tests failed." }
    }
}
