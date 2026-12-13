[CmdletBinding()]
param(
    [switch] $ValidateOnly
)

$ErrorActionPreference = 'Stop'
$executablePath = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'AltTabC.exe'))
if (-not (Test-Path -LiteralPath $executablePath -PathType Leaf)) {
    throw "AltTabC.exe was not found next to this launcher: $executablePath"
}

if ($ValidateOnly) {
    Write-Output $executablePath
    exit 0
}

$workingDirectory = Split-Path -Parent $executablePath
$elevatedTemplate = @'
$ErrorActionPreference = 'Stop'
$executablePath = '{{EXECUTABLE_PATH}}'
$workingDirectory = '{{WORKING_DIRECTORY}}'

try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'The diagnostics launcher did not receive administrator privileges.'
    }
    if (-not (Test-Path -LiteralPath $executablePath -PathType Leaf)) {
        throw "AltTabC.exe was not found: $executablePath"
    }
    Set-Location -LiteralPath $workingDirectory
    $env:ALTTABC_DIAGNOSTICS = '1'
    Start-Process -FilePath $executablePath -WorkingDirectory $workingDirectory | Out-Null
    exit 0
}
catch {
    Write-Error ($_ | Out-String)
    exit 1
}
'@

$elevatedScript = $elevatedTemplate.
    Replace('{{EXECUTABLE_PATH}}', $executablePath.Replace("'", "''")).
    Replace('{{WORKING_DIRECTORY}}', $workingDirectory.Replace("'", "''"))
$encodedCommand = [Convert]::ToBase64String(
    [Text.Encoding]::Unicode.GetBytes($elevatedScript)
)
$arguments = @(
    '-NoProfile',
    '-ExecutionPolicy',
    'Bypass',
    '-EncodedCommand',
    $encodedCommand
)

$elevated = Start-Process -FilePath 'powershell.exe' -Verb RunAs -WindowStyle Hidden `
    -PassThru -ArgumentList $arguments
$elevated.WaitForExit()
if ($elevated.ExitCode -ne 0) {
    throw "The elevated AltTabC launcher failed with exit code $($elevated.ExitCode)."
}
